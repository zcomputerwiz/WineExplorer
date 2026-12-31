#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Safe Mode and the Advanced Options menu on an installed disk (docs/SAFE_MODE.md, docs/SAFE_MODE_WORKORDER.md A1).
#
# Boots a copy-on-write overlay of an installed test disk once per phase, reaching the menu through Vintner Boot's
# Advanced Options variant (installer/vintner/advanced.conf) in Vintner's menu, which Shift held on BIOS and F8 held
# on UEFI open (Vintner Boot's docs/menu-key.md); each start reports its variant on the serial console. Then it
# checks each start:
#   safe         Safe Mode: the OS list shows the mode, the Welcome screen instead of automatic logon, only the
#                Safe Mode units run, the Explorer session has WEXMODE=safe, Wine's 32-bit and 64-bit Notepad open;
#                the Welcome screen and the desktop at 640x480 (work order C3), as in every Safe Mode, and a normal
#                start afterwards not
#   safenet      Safe Mode with Networking: the Welcome screen, NetworkManager runs, no timers, WEXMODE=safenet
#   safecmd      Safe Mode with Command Prompt: logging on starts the recovery console and no wineserver
#   nowine       Safe Mode with Command Prompt with Wine missing: the GTK greeter takes over, and logging on still
#                starts the recovery console (the test hides /usr/local/bin/wine for this boot only)
#   bootlog      Enable Boot Logging: a normal start with automatic logon, and ntbtlog.txt gains driver lines
#   debugmode    Debugging Mode (work order D4), only when named: a normal start with automatic logon, and the
#                journal at debug level on the first serial port (read without logging on, since the messages take
#                the port over); the next normal start sends none there and its serial logon works again
#   vga          Enable VGA Mode (work order D2), with a 1024x768 display profile saved for the test account: a
#                normal start with automatic logon at 640x480, the profile skipped; the next normal start restores
#                it. It counts as on XP: the menu's record goes and the last known good configuration is saved.
#                Only when named (images whose menu grays the item cannot run it).
#   vgafailed    the same start reset before the logon screen (held back 90 seconds): it was recorded, the next
#                ordinary start shows the failure screen, and that start, left to its countdown, counts and removes the
#                record. Only when named.
#   startnormal  Start WineExplorer Normally: a normal start with automatic logon, timers and networking, which the
#                start-up check counts (since 2026-11-12, as XP counts every start but Safe Mode)
#   oschoices    Return to OS Choices Menu (work order D3): a restart into the loader's own menu (vintner next-boot
#                menu); Enter there starts normally
#   normal       no key: automatic logon, the boot-mode generator wrote nothing, and the start-up check counted it;
#                the system locale is generated, the account has the default theme (Open Luna), and the taskbar is
#                painted with Notepad open (taskbar-check.py)
#   lastgood     Last Known Good Configuration (work order D3) from a generation that started successfully: with a
#                control set saved by a start that counted (a normal start first if there is none), the test adds a
#                key to the machine registry's control set and a Software key on the stopped disk; after the Last
#                Known Good start (no restart) the first is gone, the second is still there, and the replaced control
#                set is the failed copy
#   vfailed      "did not start successfully": with the logon screen held back 90 seconds for this phase, a reset
#                before the logon screen, then the next ordinary start shows the screen with its countdown; an arrow
#                key stops it, and Safe Mode with Command Prompt restarts into the variant with no menu; the next
#                start shows the screen again, its countdown starts normally and counts, and the start after shows none
#   vlasttry     D1 on a generation's last try (Vintner Boot's next-boot variant --generation): two starts reset
#                before finishing, then Safe Mode with Command Prompt on the third start's failure screen restarts into
#                that generation's variant. It leaves the generation without tries: only when named, and last. An
#                image whose Vintner Boot lacks the flag is reported, not failed.
#   lastgoodgen  last in the list: a generation 2 that never starts successfully (published from a changed variant),
#                then Last Known Good from its Advanced Options variant restarts into generation 1 (vintner next-boot
#                previous-good) and puts the registry's control set back
#   accounts     the Administrator account and hidden accounts (work order C4, C7; needs this branch's Wine, so
#                WEX_TEST_WINE): the Safe Mode Welcome screen shows Administrator and not the test
#                account hidden through SpecialAccounts\UserList, and Administrator logs on; then, in a normal start,
#                the logon screen shows neither
#   journal      the systemd journal bridge (docs/EVENTLOG_JOURNAL.md), in a normal start: wex-journal-bridge.socket is
#                active, the bridge runs as wexjournal once session 0's EventLog service has connected, and a unit that
#                fails to start on purpose is stored in session 0's System log (its description and the failure's
#                text, event 7000). An image without the bridge fails.
#   waylandsafe  Safe Mode in the Wayland session, chosen on the Welcome screen (work order A3): the message box, the
#                desktop, WEXMODE=safe, and the session runs under wexcomp. Only when named.
#   waylandcmd   Safe Mode with Command Prompt in the Wayland session: the recovery console runs in wexcomp (through
#                XWayland), with no wineserver. Only when named.
#   waylandauto  a normal start's automatic logon with Wayland saved as the test account's session (on the stopped
#                disk, put back afterwards) runs the Wayland session: LightDM has no autologin-session forcing X11.
#                Only when named.
#   waylandlogon the same account logs off and on again on the Welcome screen, without touching its session list: the
#                list follows the account, so it gets Wayland again. Only when named (WEX_TEST_WINE: this logonui).
#   waylandfallback  with wexcomp replaced by one that exits at once (on the stopped disk, put back afterwards), the
#                Wayland session ends and saves X11, so the Welcome screen's next logon is X11, and the account's saved
#                session is wine-explorer. Only when named (WEX_TEST_WINE).
#   waylandxlock with XWayland held stopped (SIGSTOP), the Wayland session's compositor alone is ended: the session
#                ends, and the Welcome screen shows, with LightDM never restarted. wexcomp ends XWayland before its
#                X display's lock goes; before, LightDM took the display, still held by XWayland, as free for the
#                greeter's X server, which could not listen, and LightDM exited, its restart logging the account on
#                again (once in eleven log offs from Wayland on UEFI, 2026-11-12; wexcomp 0d524d63). Only when named
#                (WEX_TEST_WINE).
#   shellkeys   with xterm (a Linux program) on the keyboard in the X11 session, Win+R opens Run and Ctrl+Esc the
#                Start menu (wexhost's shell keys), and Win+L locks: the Welcome screen, and logging on again returns
#                to the session with xterm. waylandshellkeys: the same in the Wayland session (wexcomp v15 and this
#                wexhost, from WEX_TEST_WINE), over zenity (native Wayland) and over xterm through XWayland, which
#                must also stay open. Only when named.
#   waylanddisplay  Display Properties' calls (WexDisplayGet/Set, the display probe) in that Wayland session change
#                the compositor's real output from 1280x800 to 1024x768, which the 32-bit program sees too; the next
#                Wayland session starts at the mode saved. Only when named (WEX_TEST_WINE and the display probes).
#                Choosing a session makes LightDM save it as the account's own, and the Safe Mode session puts the
#                saved one back (wex-session-choice); so these two phases and nowine (the GTK greeter logs on with
#                X11) leave the checksums of the test account's AccountsService file and .dmrc out of the record.
#                The saved session values themselves are compared in every phase.
#   startrec    Startup and Recovery (sysdm.cpl, work order D5): Automatically restart is on by default
#                (kernel.panic 10). Win+Pause and Ctrl+Tab open System Properties on its Advanced tab, and Settings
#                opens the dialog; a change there asks for an administrator's password (wexhost's polkit agent):
#                cancelled, the dialog stays open with no message; the Administrator's password saves it.
#                org.wineexplorer.Boot1 tells anyone the settings and refuses a change without a password; as root
#                (sudo, the test user is an administrator) it sets a 20-second boot menu, a 7-second failure countdown,
#                Automatically restart off and a kernel option; a kernel panic then waits (the power is cut). The
#                next start shows Vintner Boot's menu without a key and boots with the option. Then everything goes
#                back, /etc byte for byte (on the stopped disk), and one more start shows no menu, where a kernel panic
#                (SysRq c) and a crash of systemd (SIGSEGV to PID 1) each restart the computer.
#                Only when named, and last: a failure part-way can leave the boot menu's timeout on the boot
#                storage, which the stopped disk's root does not hold. Needs this branch's image (wex-boot1, Vintner
#                Boot with menu-timeout).
#   classic     the classic "Log On to Windows" dialog (msgina.dll, work order C4): in Safe Mode, Ctrl+Alt+Delete
#                twice on the Welcome screen shows it on black with "Safe Mode" in the corners, and the Administrator
#                logs on through it; in a normal start the first press changes nothing, the dialog fills in the last
#                user (Administrator), Options shows Shut Down..., Cancel goes back to the Welcome screen, a wrong
#                password, root and a password typed for an account without one get XP's "Logon Message", and the
#                hidden account logs on by its name typed in another case. Only when named (needs this branch's
#                msgina.dll and logonui.exe).
#   rundialog   Run (Win+R) runs what XP's runs (Wine's shell32: RunFileDlg and the default verb): `control
#                sysdm.cpl,,3` (a program and its parameters), `sysdm.cpl` (a .cpl file: cplfile's one verb),
#                `notepad %USERPROFILE%\...` (environment strings), WordPad by its quoted path and by its path with
#                spaces unquoted, each with a file; a document and a folder whose paths have spaces still open as one
#                name, the folder with no "DDE failure." (shlexec.c); a program that does not exist gets the error,
#                and Run stays open. Only when named (Wine 1d6c6a65acf
#                or later; an older image needs that shell32.dll from WEX_TEST_WINE).
#   popups      the shell's own popups on the desktop with no black box around them, and with desktop composition
#                on (HKCU Composition=1 in the guest's user.reg, which WEX_DWM_COMPOSITION=1 at packaging gives every
#                account) a soft shadow: the Start menu (the Windows key), the desktop's context menu (a right
#                click) and the tooltip of the clock (the pointer rests on it). Each is a subresult; the popup is the new viewable window after the action (the window
#                probe's list before and after), found in a screendump (installer/tests/popup-check.py). Only when
#                named, or in the chain's default stages. With composition on the Start menu and the context menu must have
#                their shadow (popup-check.py strict); the tooltip's missing shadow stays a note (it sits at the taskbar's edge).
#                A fourth subresult, combo-dropdown, drops the Run dialog's list (one command is run first so the history
#                has an entry): the list window exists hidden from the combo's creation, so the popup is a window that
#                became viewable. The dialog is clicked into its edit, then F4, Alt+Down and the arrow button are tried
#                in turn, each with its window list in $OUT/popups-combo-*.txt (batch 1139: F4 alone opened nothing).
#   shellrestart  the shell comes back after its explorer is killed (kill -9): the session's supervisor (wex_run_shell,
#                Winlogon's AutoRestartShell) starts it again, the new explorer takes over the desktop, and its taskbar is
#                there again; the desktop's context menu then has no black box around it and, with composition on, its
#                shadow. In the X11 session the programs' windows are lost with explorer's X desktop window (virtual
#                desktop); only the Wayland session keeps them. Only when named, or in the chain's default stages.
#   waylandshellrestart  shellrestart in the Wayland session (B120): Notepad is open (Run), the shell's explorer is killed
#                (kill -9), the supervisor starts it again, and the desktop is back; Notepad is still running and still
#                opens a dialog (Ctrl+O), as on XP, where the programs survive the shell. Only when named.
#   uwpxaml      setup's optional component uwp-xaml (XAML for UWP applications) on the installed image, in a normal
#                start with the test user logged on, through the setup backend as its front end calls it (as root):
#                --prepare-terms (the terms from the pinned release), --install with the accepted digest (the payload
#                downloaded, checked, unpacked into the machine root and registered through session 0), then
#                --uninstall. installer/tests/uwpxaml-check.py reads the result with the backend's own checks: before,
#                nothing installed; after the install, the backend's verification passes, the directory and
#                ComponentPath of each pinned architecture (x64, and x86 for 32-bit applications in the 32-bit
#                registry view) and every class of the receipt registered to windows.ui.xaml.dll in each view; after
#                the uninstall, none of them. The guest downloads from GitHub (QEMU's user network) unless
#                WEX_TEST_XAML_ZIP names the zips, which are then put in the component cache before the start. The log
#                says which source the install used and, for the cache, the zips' digests against the backend's pins;
#                a cached zip that is not a pinned one (a pin change without a new cache), or a cache with only some
#                of them, fails the phase instead of falling back to a download. The
#                prepared terms (under /etc) and the helper are removed on the stopped disk afterwards, outside the
#                records. Only when named, or in the chain's default stages.
# Provisioning also gives the Administrator account a random test password ($OUT/admin-password) and adds the
# account wexhidden ("Hidden Test", no password) with a value of 0 under SpecialAccounts\UserList in the logon
# prefix's registry.
# Before and after every boot it records checksums of every file and link under /etc and /var/lib/AccountsService
# and of each account's .dmrc. A boot that changes any of them fails. Every Safe Mode start must add driver lines
# to ntbtlog.txt (work order C6). Every boot also reports the guest's disk use:
# a warning from 80%, a failure from 95%.
#
#   safe-mode.sh SOURCE_VM TEST_VM [PHASE...]          (default: safe to lastgoodgen, in the order above)
#
# SOURCE_VM is an installed test disk under $VMTEST_DIR, for example from install-unattended.sh, and is never
# written. TEST_VM is replaced by a new overlay of it, which is kept for inspection; an existing TEST_VM disk that
# is not an overlay of SOURCE_VM is refused.
#   WEX_TEST_FIRMWARE=uefi        boot with OVMF (default bios, SeaBIOS): the firmware SOURCE_VM was installed with
#   WEX_SAFEMODE_FILES            how the overlay gets this branch's Safe Mode; either way one provisioning boot then
#                                 sets up the test accounts:
#                   installed     (default) SOURCE_VM already has this branch's packages (an ISO install)
#                   branch        copies this checkout's Safe Mode files onto the overlay where the package installs
#                                 them, and runs the package postinst's Safe Mode part in the guest. Files that Vintner
#                                 Boot reads only when it publishes a generation (installer/vintner/) stay as
#                                 installed.
#   WEX_TEST_WINE                 with branch: a .tar.gz of this branch's Wine (make install prefix=/usr/local into
#                                 a staging directory, packed from there), unpacked over / in the provisioning boot
#                                 before the Safe Mode files are set up. It tests Wine-side changes (logonui.exe,
#                                 wexhost) without packaging, which downloads third-party assets. With installed the
#                                 packages carry this branch's Wine.
#   WEX_TEST_PROBES               a directory with safeboot-probe32.exe and safeboot-probe64.exe (installer/tests/
#                                 safeboot-probe.c, built with MinGW). Then safe, safenet and normal also check what
#                                 Windows programs see (work order B1-B3): SM_CLEANBOOT, SafeBoot\Option, which
#                                 services run, and that an unlisted service is refused. Needs a Wine with phase B.
#                                 With tierprobe64.exe (scripts/system-tier-probe.c) safe and normal also check that a program
#                                 which asks for elevation gets the consent window in a normal start and none in Safe Mode.
#                                 waylanddisplay needs display-probe32.exe and display-probe64.exe there too
#                                 (installer/tests/display-probe.c).
#   WEX_TEST_XAML_ZIP             uwpxaml: the component's pinned zips, space-separated paths without spaces in them
#                                 (xamlshim-V-win-x64.zip and xamlshim-V-win-x86.zip), put in the image's component
#                                 cache before the start, so
#                                 the guest does not download them (the terms are still fetched); checked against the
#                                 pins by the backend as a download would be
#   WEX_TEST_PROMPT=required      safe and normal have to check the elevation prompt (tierprobe64.exe, enforced elevation, an administrator);
#                                 by default (optional) they say that they did not
#   WEX_TEST_SAFE_BOX=required    a Safe Mode logon must show the message box (work order C2); by default (optional)
#                                 the box is answered when it appears, for images whose Explorer has none
#   WEX_TEST_USER                 the account that logs on (default wineuser); it also logs on on the serial console
#   WEX_TEST_PASSWORD_FILE        its password (default: generated at provisioning, written to $OUT/password; blank passwords log on at the greeter only)
#   WEX_TEST_TILE                 its name on the Welcome screen (default: WEX_TEST_USER), clicked; Enter (the first
#                                 tile) when OCR cannot find it
#   WEX_SAFEMODE_BASELINE         one provisioning for many tests (installer/tests/run-chain.sh, review 2026-11-23):
#                   make          TEST_VM becomes a provisioned baseline of SOURCE_VM: the overlay, the provisioning
#                                 boot and its checks, no phases; then its disk is made read-only, with a record of
#                                 the inputs (the variables above, the probes, the Wine tarball, this script's
#                                 provisioning part, the installed disk)
#                   use           SOURCE_VM is such a baseline: TEST_VM is an overlay of it, with its UEFI variable
#                                 store and passwords, and no provisioning boot of its own. Refused when the inputs
#                                 differ. The disk is the one the provisioning boot left, so Vintner Boot's counts and
#                                 generations are as after a test's own provisioning (blessed, generation 1).
# Requires root, QEMU/KVM, qemu-nbd, Tesseract and ImageMagick (scripts/vmtest.py). Every VM ends stopped.
# Screenshots, logs and the configuration records go to $VMTEST_DIR/TEST_VM/safe-mode/.
set -uo pipefail

usage="usage: safe-mode.sh SOURCE_VM TEST_VM [PHASE...]"
SOURCE=${1:?$usage}
TEST=${2:?$usage}
shift 2
PHASES=("$@")
BASELINE=${WEX_SAFEMODE_BASELINE:-}
case "$BASELINE" in
    ''|use) ;;
    make) [ ${#PHASES[@]} -eq 0 ] || { echo "WEX_SAFEMODE_BASELINE=make runs no phases"; exit 2; } ;;
    *) echo "Invalid WEX_SAFEMODE_BASELINE: $BASELINE"; exit 2 ;;
esac
# lastgoodgen last: it leaves generation 2 on boot storage, which later starts would boot
[ ${#PHASES[@]} -gt 0 ] || [ "$BASELINE" = make ] \
    || PHASES=(safe safenet safecmd nowine bootlog startnormal oschoices normal lastgood vfailed lastgoodgen)
for name in "$SOURCE" "$TEST"; do
    [[ "$name" =~ ^[a-zA-Z0-9_-]+$ ]] || { echo "Invalid test VM name: $name"; exit 2; }
done
[ "$SOURCE" != "$TEST" ] || { echo "TEST_VM must differ from SOURCE_VM"; exit 2; }
for phase in "${PHASES[@]}"; do
    case "$phase" in
        safe|safenet|safecmd|nowine|bootlog|vga|startnormal|oschoices|normal|lastgood|lastgoodgen|vfailed|vlasttry|accounts|waylandsafe|waylandcmd|waylandauto|waylanddisplay|shellkeys|waylandshellkeys|vgafailed|waylandlogon|waylandfallback|waylandxlock|startrec|classic|blanklock|rundialog|popups|shellrestart|waylandshellrestart|debugmode|perf|journal|uwpxaml) ;;
        *) echo "Unknown phase: $phase"; exit 2 ;;
    esac
done
FIRMWARE=${WEX_TEST_FIRMWARE:-bios}
case "$FIRMWARE" in
    bios) START_ARGS=() ;;
    uefi) START_ARGS=(--efi) ;;
    *) echo "Invalid firmware: $FIRMWARE"; exit 2 ;;
esac
FILES=${WEX_SAFEMODE_FILES:-installed}
case "$FILES" in branch|installed) ;; *) echo "Invalid WEX_SAFEMODE_FILES: $FILES"; exit 2 ;; esac
WINE_TAR=${WEX_TEST_WINE:-}
if [ -n "$WINE_TAR" ]; then
    [ "$FILES" = branch ] || { echo "WEX_TEST_WINE needs WEX_SAFEMODE_FILES=branch"; exit 2; }
    [ -f "$WINE_TAR" ] || { echo "No Wine tarball: $WINE_TAR"; exit 2; }
fi
SAFE_BOX=${WEX_TEST_SAFE_BOX:-optional}
PROMPT=${WEX_TEST_PROMPT:-optional}
case "$PROMPT" in required|optional) ;; *) echo "Invalid WEX_TEST_PROMPT: $PROMPT"; exit 2 ;; esac
case "$SAFE_BOX" in required|optional) ;; *) echo "Invalid WEX_TEST_SAFE_BOX: $SAFE_BOX"; exit 2 ;; esac
PROBE_DIR=${WEX_TEST_PROBES:-}
if [ -n "$PROBE_DIR" ]; then
    for bits in 32 64; do
        [ -f "$PROBE_DIR/safeboot-probe$bits.exe" ] || { echo "No $PROBE_DIR/safeboot-probe$bits.exe"; exit 2; }
    done
fi
XAML_ZIP=${WEX_TEST_XAML_ZIP:-}
for zip in $XAML_ZIP; do [ -f "$zip" ] || { echo "No $zip"; exit 2; }; done
case " ${PHASES[*]} " in
    *" accounts "*)
        [ "$FILES" != branch ] || [ -n "$WINE_TAR" ] \
            || { echo "The accounts phase needs this branch's Wine: WEX_TEST_WINE"; exit 2; } ;;
esac

HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
export VMTEST_DIR=${VMTEST_DIR:-/tmp/vmtest}
V=(python3 "$REPO/scripts/vmtest.py")
. "$HERE/nbd-connect.sh"
. "$HERE/test-diag.sh"
SRC_DISK=$VMTEST_DIR/$SOURCE/disk.qcow2
STATE=$VMTEST_DIR/$TEST
OUT=$STATE/safe-mode
MNT=$STATE/root
# what the serial console showed whenever a serial logon did not answer (vmtest.py serial; B78: wait_serial failed in
# the vfailed phase on BIOS with nothing to show for it)
export VMTEST_SERIAL_LOG=$OUT/serial-transcript.log
USER_NAME=${WEX_TEST_USER:-wineuser}
HELPER=/usr/local/libexec/wex-tests/session-run.py
PROBES=/usr/local/libexec/wex-tests
NTBTLOG=/var/lib/wineexplorer/machine/drive_c/windows/ntbtlog.txt
MACHINE_REG=/var/lib/wineexplorer/machine/system.reg
LASTGOOD_DIR=/var/lib/wineexplorer/lastgood
NBD=

# Where the wineexplorer-session package installs the Safe Mode files (installer/package-wine.sh; the unit test
# scripts/test_safemode.py checks that this list matches the package). Mode, source, destination.
SAFE_MODE_FILES=(
    "755 scripts/wex-bootmode.sh usr/local/bin/wex-bootmode"
    "755 scripts/wex-session-choice.sh usr/local/bin/wex-session-choice"
    "644 installer/systemd/wex-session-choice.service lib/systemd/system/wex-session-choice.service"
    "755 scripts/wex-safe-terminal.sh usr/local/bin/wex-safe-terminal.sh"
    "755 scripts/wex-greeter.sh usr/local/bin/wex-greeter.sh"
    "755 scripts/wine-explorer-session.sh usr/local/bin/wine-explorer-session.sh"
    "755 scripts/wine-explorer-session-common.sh usr/local/bin/wine-explorer-session-common.sh"
    "755 scripts/wine-explorer-wayland-session.sh usr/local/bin/wine-explorer-wayland-session.sh"
    "644 scripts/wayland/rc.xml etc/xdg/wineexplorer/wayland/rc.xml"
    "644 installer/live-build/config/includes.chroot/etc/lightdm/lightdm.conf.d/50-wineexplorer.conf etc/lightdm/lightdm.conf.d/50-wineexplorer.conf"
    "644 installer/lightdm/90-wineexplorer-safe-mode.conf usr/share/wineexplorer/safe-greeter/lightdm/lightdm-gtk-greeter.conf.d/90-wineexplorer-safe-mode.conf"
    "755 scripts/wex-safemode-pam-check.sh usr/local/sbin/wex-safemode-pam-check.sh"
    "755 scripts/wex-domain-admit-pam.sh usr/local/sbin/wex-domain-admit-pam.sh"
    "755 scripts/wex-advanced-options.py usr/local/sbin/wex-advanced-options"
    "755 scripts/wex-boot1.py usr/local/sbin/wex-boot1"
    "644 installer/systemd/wex-boot1.service lib/systemd/system/wex-boot1.service"
    "644 installer/dbus/org.wineexplorer.Boot1.conf usr/share/dbus-1/system.d/org.wineexplorer.Boot1.conf"
    "644 installer/dbus/org.wineexplorer.Boot1.service usr/share/dbus-1/system-services/org.wineexplorer.Boot1.service"
    "644 installer/polkit/org.wineexplorer.boot1.policy usr/share/polkit-1/actions/org.wineexplorer.boot1.policy"
    "644 installer/systemd/90-wineexplorer-recovery.conf usr/lib/sysctl.d/90-wineexplorer-recovery.conf"
    "644 installer/systemd/system-recovery.conf usr/lib/systemd/system.conf.d/90-wineexplorer-recovery.conf"
    "755 scripts/wex-bootlog.sh usr/local/sbin/wex-bootlog"
    "755 scripts/wex-startup-check.sh usr/local/sbin/wex-startup-check"
    "755 scripts/wex-lastgood.sh usr/local/sbin/wex-lastgood"
    "755 installer/systemd/wex-bootmode-generator usr/lib/systemd/system-generators/wex-bootmode-generator"
    "644 installer/systemd/wex-advanced-options.target lib/systemd/system/wex-advanced-options.target"
    "644 installer/systemd/wex-advanced-options.service lib/systemd/system/wex-advanced-options.service"
    "644 installer/systemd/wex-safemode.target lib/systemd/system/wex-safemode.target"
    "644 installer/systemd/wex-safenet.target lib/systemd/system/wex-safenet.target"
    "644 installer/systemd/wex-bootlog.service lib/systemd/system/wex-bootlog.service"
    "644 installer/systemd/wex-startup-check.service lib/systemd/system/wex-startup-check.service"
    "644 installer/systemd/wex-startup-record.service lib/systemd/system/wex-startup-record.service"
    "644 installer/systemd/wex-bootmode-record.service lib/systemd/system/wex-bootmode-record.service"
    "644 installer/systemd/wex-failure-check.service lib/systemd/system/wex-failure-check.service"
    "644 installer/systemd/wex-failure-screen.service lib/systemd/system/wex-failure-screen.service"
    "644 installer/systemd/wex-plymouth-quit.service lib/systemd/system/wex-plymouth-quit.service"
    "644 installer/systemd/wex-splash-end.service lib/systemd/system/wex-splash-end.service"
    "644 installer/systemd/wex-splash-again.service lib/systemd/system/wex-splash-again.service"
    "644 installer/systemd/dropins/lightdm-wex-plymouth.conf lib/systemd/system/lightdm.service.d/wex-plymouth.conf"
    "644 installer/systemd/dropins/getty-wex-plymouth.conf lib/systemd/system/getty@tty1.service.d/wex-plymouth.conf"
    "644 installer/systemd/wexprefetchd.tmpfiles usr/lib/tmpfiles.d/wexprefetchd.conf"
    "644 installer/systemd/wexprefetchd.service lib/systemd/system/wexprefetchd.service"
)

die() { echo "FAIL: $*"; exit 1; }
running() { pgrep -f "file=$1," >/dev/null; }
wait_off() {
    local _
    for _ in $(seq 1 "$1"); do
        running "$STATE/disk.qcow2" || return 0
        sleep 1
    done
    return 1
}

attach() {   # attach ro|rw: connect the overlay and mount its root file system on $MNT
    local part rootdev='' _
    nbd_connect "$1" "$STATE/disk.qcow2" || return 1   # nbd-connect.sh: safe with other tests running
    udevadm settle 2>/dev/null || true
    for _ in $(seq 1 30); do
        for part in "$NBD"p*; do
            [ -b "$part" ] && [ "$(blkid -o value -s TYPE "$part" 2>/dev/null)" = ext4 ] && rootdev=$part
        done
        [ -n "$rootdev" ] && break
        sleep 1
    done
    [ -n "$rootdev" ] || { echo "no ext4 root file system on $NBD"; detach; return 1; }
    mkdir -p "$MNT"
    if [ "$1" = ro ]; then
        mount -o ro,noload "$rootdev" "$MNT" || { detach; return 1; }
    else
        mount "$rootdev" "$MNT" || { detach; return 1; }
    fi
}

detach() {
    if mountpoint -q "$MNT"; then umount "$MNT"; fi
    if [ -n "$NBD" ]; then qemu-nbd --disconnect "$NBD" >/dev/null 2>&1; fi
    NBD=
}

cleanup() {
    detach
    "${V[@]}" stop "$TEST" >/dev/null 2>&1 || true
}
trap cleanup EXIT

snapshot() {   # snapshot FILE: the configuration record, and FILE.ntbtlog with ntbtlog.txt's driver line count
    attach ro || return 1
    (
        cd "$MNT" || exit 1
        find etc var/lib/AccountsService home -xdev \( -path 'home/*/*' -a ! -name .dmrc \) -prune -o -type f -print0 \
            | sort -z | xargs -0 -r sha256sum 2> "$1.unreadable"
        find etc var/lib/AccountsService -xdev -type l -printf '%p -> %l\n' | sort
        # each account's saved session, X11 or Wayland, which no Safe Mode logon may change: compared in every
        # phase, also where the files' checksums are left out (on images that keep it, wex-session-choice)
        if [ -x usr/local/bin/wex-session-choice ]; then
            for f in var/lib/AccountsService/users/*; do
                [ -f "$f" ] || continue
                printf 'session-choice %s xsession=%s dmrc=%s\n' "${f##*/}" "$(sed -n 's/^XSession=//p' "$f" | head -n 1)" \
                    "$(sed -n 's/^Session=//p' "home/${f##*/}/.dmrc" 2>/dev/null | head -n 1)"
            done
        fi
    ) > "$1"
    local rc=$?
    driver_lines "$MNT$NTBTLOG" > "$1.ntbtlog" 2>/dev/null || echo 0 > "$1.ntbtlog"
    # FILE.lastgood: 1 when the menu offers Last Known Good (work order D3), which moves the items below it
    if [ -x "$MNT/usr/local/sbin/wex-lastgood" ] && [ -s "$MNT$LASTGOOD_DIR/controlset.reg" ]; then
        echo 1
    else
        echo 0
    fi > "$1.lastgood"
    diag_busy_collect   # after every phase, also one that passed
    detach
    return $rc
}
lkg() { cat "$OUT/before-$PHASE.txt.lastgood" 2>/dev/null || echo 0; }

driver_lines() {   # driver_lines FILE: ntbtlog.txt's "Loaded driver" lines; UTF-16 with a BOM (C6), plain text before
    if [ "$(od -An -N2 -tx1 "$1" 2>/dev/null | tr -d ' \n')" = fffe ]; then
        iconv -f UTF-16 -t UTF-8 "$1" | grep -c 'Loaded driver'
    else
        grep -c 'Loaded driver' "$1"
    fi
}

# ---- one boot per phase; fail() ends the phase (each phase runs in a subshell) ----

fail() {
    if [ -n "${SUB:-}" ]; then   # inside a subresult (subresult below): only that part ends; the phase goes on
        echo "FAIL ($PHASE/$SUB): $*"
        "${V[@]}" shot "$TEST" "$OUT/$PHASE-$SUB-fail.png" >/dev/null 2>&1
        exit 1
    fi
    echo "FAIL ($PHASE): $*"
    "${V[@]}" shot "$TEST" "$OUT/$PHASE-fail.png" >/dev/null 2>&1
    "${V[@]}" text "$TEST" 2>/dev/null | sed -n 1,30p
    # The VM is then stopped, not shut down: Alt+SysRq+W first logs the tasks that are blocked and where (a menu that
    # never showed: plymouthd, 2026-11-11), and Alt+SysRq+S writes this boot's journal to the disk, where journalctl
    # --directory can read it afterwards (the overlay allows every SysRq function, 90-wex-test-sysrq.conf)
    # B93: the same key makes the guest's wex-test-stuck-dump.service write the state of the units, the bus and the
    # blocked tasks to the serial port and the disk (no login needed), collected here before the VM is stopped
    if running "$STATE/disk.qcow2"; then
        diag_capture
        "${V[@]}" key "$TEST" alt-sysrq-s >/dev/null 2>&1 && sleep 3
    fi
    # the failed boot's journal, saved with the other evidence (the VM is stopped, so the disk can be read): the
    # serial getty's and the boot's lines are what B78 needed
    if [ "${SAVE_JOURNAL_ON_FAIL:-1}" = 1 ] && [ -e "$STATE/disk.qcow2" ]; then
        "${V[@]}" stop "$TEST" >/dev/null 2>&1; sleep 2
        if attach ro >/dev/null 2>&1; then
            journalctl --directory="$MNT/var/log/journal" -b 0 --no-pager -o short-monotonic \
                > "$OUT/$PHASE-journal.txt" 2>&1 || true
            echo "  the guest's journal of this boot: $OUT/$PHASE-journal.txt ($(wc -l < "$OUT/$PHASE-journal.txt") lines)"
            diag_collect
            detach
        fi
    fi
    exit 1
}
# Named subresults (review 2026-11-23, "Needs a decision" #3): a phase whose checks are independent of each other
# (Startup and Recovery, the Run dialog's variants) runs each as a subresult, so that one failure does not hide the
# others' results and costs no extra boot. A subresult's fail() ends only it (a screenshot PHASE-NAME-fail.png); the
# phase fails at its end when any did. What later parts depend on (the VM's power, a state the phase changed and
# must put back) stays outside subresults, where fail() ends the phase as before; a part that needs one that
# failed is skipped (needs).
SUBRESULTS_FAILED=
subresult() {   # subresult NAME COMMAND...: run COMMAND (a function) as the subresult NAME
    local name=$1 rc
    shift
    ( SUB=$name; "$@" )
    rc=$?
    if [ "$rc" -eq 0 ]; then
        echo "  PASS $PHASE/$name"
        echo "PASS $PHASE/$name" >> "$OUT/subresults.txt"
    else
        echo "FAIL $PHASE/$name" >> "$OUT/subresults.txt"
        SUBRESULTS_FAILED="$SUBRESULTS_FAILED $name"
    fi
    return "$rc"
}
needs() {   # needs NAME PART...: skip NAME (recorded) when one of the parts it depends on failed
    local name=$1 part
    shift
    for part in "$@"; do
        case " $SUBRESULTS_FAILED " in
            *" $part "*) echo "  SKIP $PHASE/$name (needs $part)"; echo "SKIP $PHASE/$name" >> "$OUT/subresults.txt"; return 1 ;;
        esac
    done
}
subresults_end() {   # at a phase's end: the phase fails when a subresult did
    [ -z "$SUBRESULTS_FAILED" ] && return 0
    echo "FAIL ($PHASE): subresults failed:$SUBRESULTS_FAILED"
    exit 1
}

gsh() { "${V[@]}" sh "$TEST" "$USER_NAME" "$PWFILE" "$1" --timeout "${2:-60}"; }
start_vm() { "${V[@]}" start "$TEST" "${START_ARGS[@]}" >/dev/null || fail "QEMU did not start"; }
shot() { "${V[@]}" shot "$TEST" "$OUT/$PHASE-$1.png" >/dev/null; }
screen_sum() { "${V[@]}" shot "$TEST" >/dev/null 2>&1; md5sum < "$STATE/screen.ppm"; }
wait_text() { "${V[@]}" wait "$TEST" "$1" --timeout "$2" >/dev/null; }
# The Run dialog in a Wayland session, which the window probe cannot see: by any of its texts, since the OCR now and then misses the
# first line of an open dialog (b1275g)
open_dialog_shows() { wait_text "Files of type" 15 || wait_text "File name" 5 || wait_text "Look in" 5; }
run_dialog_shows() { wait_text "Type the name" 15 || wait_text "and Wine will open" 5 || wait_text "Browse" 5; }

open_menu() {
    # Vintner Boot's menu shows while Shift is held on BIOS (its GRUB's keystatus --shift, then no timeout) and after a
    # key press on UEFI (systemd-boot). Each generation's variants follow it, and the menu highlights the generation,
    # so the Advanced Options variant is one item down. Its start counts nothing (Vintner Boot's docs/variants.md).
    # GRUB checks Shift within 2 seconds of power-on, so the VM starts paused and the key is held from its first
    # instruction (vmtest hold --cont); systemd-boot comes later on OVMF.
    # A start that misses the menu goes on to the desktop, where the start-up check counts it, and so saves the
    # control set as Last Known Good (2026-11-12, OVMF: lastgood then "restored" the change it had to undo). The disk
    # is snapshotted first and put back before the second try. One snapshot at a time, replaced at the next menu.
    local try oneshot menu_wait err
    qemu-img snapshot -d menu-try "$STATE/disk.qcow2" >/dev/null 2>&1
    qemu-img snapshot -c menu-try "$STATE/disk.qcow2" || fail "cannot snapshot the overlay before the menu"
    for try in 1 2 3; do
        # UEFI: systemd-boot (no timeout) shows the menu only when a key is waiting in OVMF's input buffer at the one
        # moment it looks, and a busy host misses that (2026-11-16: with every CPU busy, a held F8 0 of 4, taps 2 of
        # 4). So the VM's own variable store gets LoaderConfigTimeoutOneShot while it is off (vmtest loader-timeout,
        # 2026-11-18): the loader shows the menu at this start without any key, whatever the load, and deletes the
        # variable. Taps of F8 stay the fallback for a VM without a variable store (no split OVMF files).
        oneshot=0
        if [ "$FIRMWARE" != bios ]; then
            if err=$("${V[@]}" loader-timeout "$TEST" 120 2>&1 >/dev/null); then oneshot=1
            else   # said aloud: without virt-fw-vars batch 1261 missed the menu three times (2026-12-22)
                echo "  WARNING: the boot menu cannot be made to wait, F8 is tapped instead: $(tail -n 1 <<< "$err")"
            fi
        fi
        "${V[@]}" start "$TEST" "${START_ARGS[@]}" --paused >/dev/null || fail "QEMU did not start"
        menu_wait=30
        if [ "$FIRMWARE" = bios ]; then
            "${V[@]}" hold "$TEST" shift 6 --cont >/dev/null 2>&1
        elif [ "$oneshot" = 1 ]; then
            "${V[@]}" cont "$TEST" >/dev/null 2>&1
            menu_wait=90   # OVMF reaches the loader later on a busy host; the menu then waits 120 seconds
        else
            "${V[@]}" hold "$TEST" f8 40 --cont --tap >/dev/null 2>&1
        fi
        if wait_text "Advanced Options" "$menu_wait"; then
            shot loader
            move_down 1
            shot loader-variant
            "${V[@]}" key "$TEST" ret >/dev/null
            # The menu shows within seconds. In a few starts the screen stayed black for about three minutes
            # (2026-11-10/11), with nothing in the journal meanwhile: then log every task's state and kernel stack
            # (SysRq T) while it lasts, and wait on.
            if ! wait_text "Advanced Options Menu" 30; then
                echo "  WARNING: no menu after 30 seconds; tasks logged (SysRq T, $(date +%T))"
                shot slow-menu
                "${V[@]}" key "$TEST" alt-sysrq-t >/dev/null 2>&1
            fi
            if ! wait_text "Advanced Options Menu" 150; then
                # The menu redraws the lines a key changes: if Down shows them, it runs but its screen was not
                # visible (seen once on BIOS, 2026-11-10)
                shot no-menu
                "${V[@]}" key "$TEST" down >/dev/null
                if wait_text "Safe Mode" 15; then
                    shot after-down
                    fail "the menu ran, but showed nothing until a key was pressed"
                fi
                fail "the Advanced Options variant did not start the menu"
            fi
            sleep 3
            shot menu
            VIA_MENU=1
            # the bar comes with the menu's first full drawing, which on a busy computer can come after the text (batch 1276's second
            # check: the bar was there in the failure's picture)
            local bar=
            for _ in $(seq 1 20); do bar=$(highlight_row); [ "$bar" = "$ROW_NORMALLY" ] && break; sleep 0.5; done
            [ "$bar" = "$ROW_NORMALLY" ] || fail "the menu did not open on Start WineExplorer Normally (the bar is on row ${bar:-none})"
            return 0
        fi
        [ "$try" = 3 ] && fail "no Vintner Boot menu with the Advanced Options variant"
        shot no-loader-menu
        echo "  (Vintner Boot's menu did not show; starting again from the disk as it was)"
        "${V[@]}" stop "$TEST" >/dev/null 2>&1
        wait_off 60 || fail "the VM did not stop"
        qemu-img snapshot -a menu-try "$STATE/disk.qcow2" || fail "cannot put the overlay back after the missed menu"
    done
}

move_down() {   # move_down N: N items down; a key the screen does not show is pressed again
    local _ try before
    for _ in $(seq 1 "$1"); do
        before=$(screen_sum)
        for try in 1 2 3; do
            "${V[@]}" key "$TEST" down >/dev/null
            sleep 0.5
            [ "$(screen_sum)" != "$before" ] && break
            [ "$try" = 3 ] && fail "Down was not taken"
        done
    done
}

# The Advanced Options menu's rows (scripts/wex-advanced-options.py, laid out as XP's, work order C5). The menu opens
# on Start Normally and wraps round, so pressing Down until the highlight bar is on a row gets there whatever presses
# were lost (one was, on OVMF, 2026-11-11). The bar's row comes from a screenshot (highlight-row.py).
ROW_SAFE=4 ROW_SAFENET=5 ROW_SAFECMD=6 ROW_BOOTLOG=8 ROW_VGA=9 ROW_LASTGOOD=10 ROW_DEBUG=12 ROW_NORMALLY=15 ROW_OSCHOICES=17

highlight_row() { "${V[@]}" shot "$TEST" >/dev/null 2>&1 && python3 "$HERE/highlight-row.py" "$STATE/screen.ppm"; }

select_row() {   # select_row ROW: Down until the highlight bar is on ROW
    local _ wait row before
    row=$(highlight_row)
    for _ in $(seq 1 16); do
        [ "$row" = "$1" ] && return 0
        before=$row
        "${V[@]}" key "$TEST" down >/dev/null
        for wait in 1 2 3 4; do   # until the bar moves; a press it does not show is made again
            sleep 0.5
            row=$(highlight_row)
            [ "$row" != "$before" ] && break
        done
    done
    fail "the highlight did not reach row $1 (last on row ${row:-none})"
}

menu_choice() {   # menu_choice ROW LABEL: choose the item on ROW, check the OS list shows LABEL, start
    local try before screen
    open_menu
    select_row "$1"
    for try in 1 2 3; do
        before=$(screen_sum)
        "${V[@]}" key "$TEST" ret >/dev/null
        sleep 1
        [ "$(screen_sum)" != "$before" ] && break
    done
    wait_text "operating system to start" 10 || fail "no OS list after the choice"
    screen=$("${V[@]}" text "$TEST")
    grep -q "$2" <<< "$screen" || fail "the OS list does not show '$2'"
    shot oslist
    "${V[@]}" key "$TEST" ret >/dev/null
}

logon_screen() {   # the Welcome screen (logonui.exe)
    wait_text "To begin" 240 || fail "no Welcome screen (automatic logon in Safe Mode, or the GTK greeter?)"
    shot logon
}

logon() {   # logon [TILE PASSWORD_FILE]: click a tile (by default the test user's), then the password if it has one
    local tile=${1:-${WEX_TEST_TILE:-$USER_NAME}} pwfile=${2:-$PWFILE}
    if ! "${V[@]}" clicktext "$TEST" "$tile" --timeout 15 >/dev/null 2>&1; then
        [ -z "${1:-}" ] || fail "no tile '$tile' on the Welcome screen"
        echo "  (OCR did not find the tile '$tile'; Enter starts the first tile's logon)"
        "${V[@]}" key "$TEST" ret >/dev/null
    fi
    if [ -s "$pwfile" ]; then
        # "Type your password" under the name; the pointer, left on the name, can hide the second word
        wait_text "Type your" 30 || wait_text "password" 5 || fail "no password box on the Welcome screen"
        "${V[@]}" type "$TEST" "$(cat "$pwfile")"
        "${V[@]}" key "$TEST" ret >/dev/null
    fi
}

tiles() {   # the Welcome screen's text (OCR), for checking which tiles it shows
    "${V[@]}" text "$TEST" | tr '\n' ' '
}

logon_screen_gtk() {   # the GTK greeter, the last resort when Wine does not start
    wait_text "Cancel" 240 || fail "no GTK greeter"
    shot logon-gtk
}

expect_black_greeter() {   # work order A4: the GTK greeter is black, with no distribution art, on images that have
                           # its drop-in; older images are reported, not failed. Its panel is at the top, so the
                           # bottom left corner shows the background.
    local rgb
    if ! gsh 'test -f /usr/share/wineexplorer/safe-greeter/lightdm/lightdm-gtk-greeter.conf.d/90-wineexplorer-safe-mode.conf && echo a4=yes' \
            | grep '^a4=yes' >/dev/null; then
        echo "  (this image's GTK greeter keeps the distribution's background)"
        return 0
    fi
    "${V[@]}" shot "$TEST" >/dev/null 2>&1 || fail "no screenshot"
    rgb=$(python3 "$HERE/screen-pixel.py" "$STATE/screen.ppm" 4 -5) || fail "cannot read the screenshot"
    echo "  greeter background: $rgb"
    [ "$rgb" = "0 0 0" ] || fail "the GTK greeter's background is not black: $rgb"
}

logon_gtk() {   # the GTK greeter asks for the user name, then the password
    "${V[@]}" type "$TEST" "$USER_NAME"
    "${V[@]}" key "$TEST" ret >/dev/null
    sleep 4
    if [ -s "$PWFILE" ]; then
        "${V[@]}" type "$TEST" "$(cat "$PWFILE")"
        "${V[@]}" key "$TEST" ret >/dev/null
    else
        # an account without a password is authenticated at once and the greeter waits for Log In; OCR does not
        # always read that button, so fall back to its place: the greeter's box is centred, and the button sits 96
        # pixels right of and 40 below the screen's centre (736,440 at 1280x800, 416,280 at Safe Mode's 640x480)
        if ! "${V[@]}" clicktext "$TEST" "Log In" >/dev/null 2>&1; then
            local size w h
            "${V[@]}" shot "$TEST" >/dev/null 2>&1
            size=$(head -n 2 "$STATE/screen.ppm" | tail -n 1)
            w=${size% *} h=${size#* }
            case "$w$h" in ''|*[!0-9]*) w=1280 h=800 ;; esac
            "${V[@]}" click "$TEST" $((w / 2 + 96)) $((h / 2 + 40)) >/dev/null
        fi
    fi
}

# prefetch is "absent" on images made before the prefetch service (docs/PREFETCH_SERVICE.md); disk is the root
# file system's use in percent
STATE_CMD='printf "mode=%s default=%s nm=%s timers=%s cron=%s prefetch=%s disk=%s variant=%s\n" "$(wex-bootmode)" "$(systemctl get-default)" "$(systemctl is-active NetworkManager.service)" "$(systemctl list-units --type=timer --state=active --no-legend | wc -l)" "$(systemctl is-active cron.service)" "$(if [ -e /lib/systemd/system/wexprefetchd.socket ]; then systemctl is-active wexprefetchd.socket; else echo absent; fi)" "$(df --output=pcent / | tail -n 1 | tr -d " %")" "$(grep -o "vintner[.]variant=[a-z0-9_]*" /proc/cmdline | cut -d= -f2 | grep . || echo none)"'

kv_check() {   # kv_check LINE key=value|key!=value...: prints the first expectation LINE does not meet
    local line=$1 kv
    shift
    for kv in "$@"; do
        case "$kv" in
            *!=*) case " $line " in *" ${kv%%!=*}=${kv#*!=} "*) echo "$kv"; return 1 ;; esac ;;
            *) case " $line " in *" $kv "*) ;; *) echo "$kv"; return 1 ;; esac ;;
        esac
    done
}

expect_state() {   # expect_state key=value|key!=value...: the guest's mode and units, read on the serial console
                   # (also the variant: the Advanced Options one after the menu, else none)
    local line miss disk variant
    line=$(gsh "$STATE_CMD" | grep '^mode=' | tail -n 1)
    echo "  $line"
    [ -n "$line" ] || fail "no answer on the serial console"
    if [ -n "${VIA_MENU:-}" ]; then variant=variant=advanced; else variant=variant=none; fi
    miss=$(kv_check "$line" "$@" "$variant") || fail "expected $miss: $line"
    # a full test disk makes every later result unreliable (VMs have run out of space before)
    disk=${line##*disk=}
    disk=${disk%% *}
    case "$disk" in ''|*[!0-9]*) fail "no disk use in: $line" ;; esac
    if [ "$disk" -ge 95 ]; then fail "the guest's root file system is ${disk}% full"; fi
    if [ "$disk" -ge 80 ]; then echo "  WARNING: the guest's root file system is ${disk}% full"; fi
}

expect_screen() {   # expect_screen WxH|!WxH: the VM's screen size, from a screenshot's PPM header. Safe Mode runs at
                    # 640x480 (work order C3) on images whose greeter sets it; older images are reported, not failed.
    local size
    if [ "$1" = 640x480 ] && ! gsh 'grep -q -- "--mode 640x480" /usr/local/bin/wex-greeter.sh && echo c3=yes' | grep '^c3=yes' >/dev/null; then
        echo "  (this image's greeter does not set 640x480 in Safe Mode)"
        return 0
    fi
    "${V[@]}" shot "$TEST" >/dev/null 2>&1 || fail "no screenshot"
    size=$(head -n 2 "$STATE/screen.ppm" | tail -n 1 | tr ' ' x)
    echo "  screen ${size:-unknown}"
    case "$1" in
        !*) [ "$size" != "${1#!}" ] || fail "the screen is ${1#!}" ;;
        *) [ "$size" = "$1" ] || fail "the screen is ${size:-unknown}, expected $1" ;;
    esac
}

expect_session_mode() {   # the logged-on Explorer session's WEXMODE
    local out
    # as root: an administrator's elevated Safe Mode desktop runs with the system group, so only root reads its
    # environment (the session script's, which the account can read, has WEXMODE only as exported later, not in /proc)
    out=$(as_root "python3 $HELPER --user $USER_NAME --report")
    grep -qx "WEXMODE=$1" <<< "$out" || fail "the Explorer session does not have WEXMODE=$1: $(tr '\n' ' ' <<< "$out")"
    echo "  session WEXMODE=$1"
}

# ---- what the session shows: window probes (session-run.py), OCR only where the image has no xwininfo ----
# The functional checks wait for windows (their titles, the desktop view and the taskbar) read from the session's X
# server over the serial console, not for OCR of a screenshot: OCR missed a desktop that was up (classic, 2026-11-23)
# and read the 64-bit Notepad's title as "f wex-notepad64.bct - Notepad slele4" (lastgood, batch b1123a). Screenshots
# are still taken, and the deliberate appearance checks (colours, sizes, text inside dialogs) stay OCR or pixels.

session_probe() {   # session_probe USER SERIAL_TIMEOUT ARGS: session-run.py's probe in USER's session; another
                    # account's (Administrator, wexhidden) through sudo, since its X authority is not the test user's
    local user=$1 timeout=$2
    shift 2
    if [ "$user" = "$USER_NAME" ]; then
        gsh "python3 $HELPER --user $user $*" "$timeout" 2>/dev/null
    else
        as_root "python3 $HELPER --user $user $*" "$timeout" 2>/dev/null
    fi
}

wait_window() {   # wait_window REGEX TIMEOUT [OCR_TEXT [USER]]: a viewable window whose title matches REGEX (no single
                  # quotes in it); OCR of OCR_TEXT (default REGEX) on an image without xwininfo or without an answer
    local out
    out=$(session_probe "${4:-$USER_NAME}" $(($2 + 40)) "--wait-window '$1' --timeout $2")
    case "$out" in
        *"window=none"*) return 1 ;;
        *"window="*) return 0 ;;
    esac
    [ -n "$out" ] || echo "  (no answer from the window probe; OCR for '${3:-$1}')"
    wait_text "${3:-$1}" "$2"
}

window_gone() {   # window_gone REGEX TIMEOUT: no viewable window's title matches REGEX any more (a bounded wait after
                  # closing one, instead of a fixed sleep): 0, or 1 while it is open; 2 (after 2 seconds) on an image
                  # without the probe
    local out
    out=$(session_probe "$USER_NAME" $(($2 + 40)) "--gone-window '$1' --timeout $2")
    case "$out" in
        *"window=gone"*) return 0 ;;
        *"window=still-open"*) return 1 ;;
    esac
    sleep 2
    return 2
}

desktop() {   # desktop TIMEOUT [USER]: the Explorer desktop of USER's session (default the test account): its desktop
              # view and its taskbar are up (window probe); "Recycle Bin" by OCR on an image without xwininfo
    local user=${2:-$USER_NAME} DESKTOP_TEXT=${DESKTOP_TEXT:-Recycle Bin} start=$SECONDS end=$((SECONDS + $1)) left out=
    # first the serial console, with short calls (vmtest.py sends nothing until the getty's prompt shows); a long
    # probe sent while the machine starts would wait behind the login. A console that gives no prompt for a minute
    # (B78: silent after a warm reboot) does not fail the stage: the desktop is then looked for by OCR, as before the
    # window probes, and the log says so.
    while [ "$SECONDS" -lt "$end" ]; do
        gsh 'echo serial=up' 20 2>/dev/null | grep '^serial=up' >/dev/null && break
        if [ $((SECONDS - start)) -ge 60 ] && wait_text "$DESKTOP_TEXT" 5; then
            echo "  (the serial console gave no prompt for $((SECONDS - start)) seconds: the desktop found by OCR, not by the window probe)"
            shot desktop
            return 0
        fi
        sleep 5
    done
    while left=$((end - SECONDS)); [ "$left" -gt 0 ]; do
        out=$(session_probe "$user" $((left + 40)) "--wait-desktop --timeout $left")
        case "$out" in
            *desktop=ready*) echo "  $(grep -m1 -o 'desktop=ready.*' <<< "$out")"; shot desktop; return 0 ;;
            *probe=unavailable*)
                wait_text "$DESKTOP_TEXT" "$((end - SECONDS))" || fail "no Explorer desktop (OCR)"
                shot desktop
                return 0 ;;
            *desktop=none*) break ;;
        esac
        # no answer on the serial console: still starting, or gone silent (B78); OCR meanwhile
        if wait_text "$DESKTOP_TEXT" 5; then
            echo "  (no answer from the window probe over the serial console: the desktop found by OCR)"
            shot desktop
            return 0
        fi
        sleep 5
    done
    [ -n "$out" ] || out="(the serial console gave no answer; OCR did not find \"Recycle Bin\" either)"
    sed 's/^/  | /' <<< "$out" | tail -n 25
    fail "no Explorer desktop for $user after $1 seconds (window probe)"
}

safe_desktop() {   # safe_desktop TIMEOUT [USER]: after a Safe Mode logon the message box (work order C2, titled
                   # "Desktop"), answered with Enter (Yes, the default), then the desktop, which shows no taskbar
                   # until the box is answered. WEX_TEST_SAFE_BOX=required fails when there is no box.
    local end=$((SECONDS + $1)) screen seen= user=${2:-$USER_NAME} out ocr=
    while [ "$SECONDS" -lt "$end" ]; do
        out=$(session_probe "$user" 60 "--wait-window '^Desktop\$' --timeout 10")
        case "$out" in
            *probe=unavailable*|'') ocr=1; break ;;   # no xwininfo, a Wayland session, or no answer: OCR
            *"window=Desktop"*) seen=1; shot box; "${V[@]}" key "$TEST" ret >/dev/null; break ;;
        esac
        out=$(session_probe "$user" 40 "--wait-desktop")
        case "$out" in *desktop=ready*) break ;; esac
    done
    if [ -n "$ocr" ]; then
        while [ "$SECONDS" -lt "$end" ]; do
            # The box is drawn classic (no visual style in Safe Mode): Tesseract's own threshold reads none of its
            # text beside the blue caption, the explicit one (--white) reads it whole
            screen=$({ "${V[@]}" text "$TEST"; "${V[@]}" text "$TEST" --white; } 2>/dev/null | tr '\n' ' ')
            case "$screen" in
                # OCR reads the first line whole, or else the last ("To keep working in Safe Mode, click Yes. To log")
                *"running in Safe Mode"*|*"click Yes. To log"*) seen=1; shot box; "${V[@]}" key "$TEST" ret >/dev/null; break ;;
                *"Recycle Bin"*) break ;;
            esac
            sleep 3
        done
    fi
    if [ -n "$seen" ]; then
        echo "  Safe Mode message box answered with Yes"
    elif [ "$SAFE_BOX" = required ]; then
        fail "no Safe Mode message box after logon"
    else
        echo "  (no Safe Mode message box)"
    fi
    desktop 120 "$user"
}

wait_serial() {   # wait_serial TIMEOUT: until the serial console answers; vmtest.py sh waits 15 s for a login prompt
    local end=$((SECONDS + $1))
    while [ "$SECONDS" -lt "$end" ]; do
        gsh 'echo serial=up' 10 2>/dev/null | grep '^serial=up' >/dev/null && return 0
        sleep 3
    done
    # what the guest writes to the port when nothing is sent (a getty that prints its prompt late shows here), then
    # the screen; fail() saves the guest's journal
    echo "  the serial console did not answer; listening for 8 seconds"
    "${V[@]}" listen "$TEST" 8 2>&1 | tail -n 20 > "$OUT/$PHASE-serial-listen.txt" || true
    shot serial-silent 2>/dev/null || true
    return 1
}

expect_check() {   # the start-up check (scripts/wex-startup-check.sh) finished without error this boot. Its verdict
                   # is in the system journal, which the test user cannot read; whether Vintner Boot counted the
                   # start shows at the next one (vfailed, lastgoodgen).
    local out
    # the check ends once the desktop is up. When the start counts, wex-startup-record.service then records the
    # acknowledged fall-back failure with `vintner status` (wex-advanced-options --ack-failure) and saves the control
    # set, so wait for it to end first
    wait_unit_active wex-startup-check.service 90 || true
    wait_unit_done wex-startup-record.service 90 || echo "  wex-startup-record.service has not ended"
    out=$(gsh 'systemctl show -p ActiveState -p Result wex-startup-check.service | tr "\n" " "' | grep 'ActiveState=' | tail -n 1)
    echo "  start-up check: $out"
    case " $out " in
        *" ActiveState=active "*) case " $out " in *" Result=success "*) return 0 ;; esac ;;
    esac
    fail "the start-up check did not finish successfully: ${out:-no answer}"
}

wait_unit_active() {   # wait_unit_active UNIT TIMEOUT: a oneshot unit with RemainAfterExit=yes has run to its end
    local end=$((SECONDS + $2))
    while [ "$SECONDS" -lt "$end" ]; do
        gsh "systemctl show -p ActiveState --value $1" | tr -d '\r' | grep -x active >/dev/null && return 0
        sleep 5
    done
    return 1
}

wait_unit_done() {   # wait_unit_done UNIT TIMEOUT: a oneshot unit has no job left and does not run (it may never have)
    local end=$((SECONDS + $2)) out
    while [ "$SECONDS" -lt "$end" ]; do
        out=$(gsh "systemctl show -p Job -p ActiveState $1 | tr '\n' ' '" | tr -d '\r' | grep 'ActiveState=' | tail -n 1)
        case " $out " in
            *" Job="[1-9]*|*" ActiveState=activating "*|"  ") ;;
            *) return 0 ;;
        esac
        sleep 5
    done
    return 1
}

# the pattern scripts/wex-startup-check.sh uses for the Welcome screen (scripts/test_safemode.py keeps them equal)
LOGONUI_PATTERN='^([^ ]*[\/])?logonui\.exe( |$)'

expect_logonui_process() {   # on the Welcome screen: the start-up check's pattern finds logonui.exe, and only it
    local out
    out=$(gsh "pgrep -u lightdm -a -f logonui | cut -c1-150; echo matched=\$(pgrep -u lightdm -f '$LOGONUI_PATTERN' | wc -l)")
    sed 's/^/  lightdm: /' <<< "$out" | grep -v '^  lightdm: $'
    grep -qx 'matched=1' <<< "$out" || fail "the start-up check's pattern does not match exactly one logonui.exe process"
}

countdown() {   # the failure screen's countdown, or nothing when its line is gone
    "${V[@]}" text "$TEST" | sed -n 's/.*Seconds until WineExplorer starts: *\([0-9][0-9]*\).*/\1/p' | sed -n 1p
}

failure_screen() {   # "WineExplorer did not start successfully", with its countdown running
    local first second
    wait_text "did not start successfully" 240 || fail "no failure screen"
    shot failure
    first=$(countdown)
    sleep 3
    second=$(countdown)
    echo "  failure screen; countdown ${first:-?}, three seconds later ${second:-?}"
    [ -n "$first" ] && [ -n "$second" ] || fail "no countdown on the failure screen"
    [ "$second" -lt "$first" ] || fail "the countdown does not count down ($first, then $second)"
}

programs_32_64() {   # the regression check: Wine's 32-bit (syswow64) and 64-bit (system32) Notepad open
    local bits dir
    for bits in 32 64; do
        if [ "$bits" = 32 ]; then dir=syswow64; else dir=system32; fi
        gsh "echo $bits-bit Notepad > /tmp/wex-notepad$bits.txt; python3 $HELPER --user $USER_NAME C:/windows/$dir/notepad.exe Z:/tmp/wex-notepad$bits.txt" >/dev/null \
            || fail "could not start the $bits-bit Notepad"
        wait_window "wex-notepad$bits[.]txt - Notepad" 60 "wex-notepad$bits" || fail "the $bits-bit Notepad did not open"
        shot "notepad$bits"
        echo "  $bits-bit Notepad open"
    done
}

expect_safeboot() {   # expect_safeboot 0|1|2|cmd: what Windows programs see, from the 32-bit and the 64-bit probe.
                      # cmd: Safe Mode with Command Prompt, run from the serial console, as from the recovery console
    local bits out miss raw run want=() refused=spooler=1084
    [ -n "$PROBE_DIR" ] || return 0
    # With enforced elevation the probe (a limited token) may not open the spooler to start it at all, as on Windows:
    # access denied comes before the Safe Mode refusal. The service filter is still seen in NDIS and nsiproxy.
    local enforced=0 admin=0 elevated=()
    if gsh 'test -f /usr/local/share/wineexplorer/elevation.enable && echo elevation=enforced' 30 2>/dev/null \
            | grep '^elevation=enforced' >/dev/null; then
        refused=spooler=open-5
        enforced=1
        gsh "/usr/local/libexec/wineexplorer/wex-is-admin '$USER_NAME' && echo admin=yes" 30 2>/dev/null \
            | grep '^admin=yes' >/dev/null && admin=1
    fi
    # With enforced elevation an administrator's programs have the full token in Safe Mode (UAC does not run there,
    # docs/SAFE_MODE_ELEVATED_DESKTOP.md) and the limited one in a normal start. Elevated, the probe may open the
    # spooler, and the Safe Mode refusal (ERROR_NOT_SAFEBOOT_SERVICE) is what it sees, as on Windows.
    if [ "$enforced" = 1 ] && [ "$admin" = 1 ]; then
        case "$1" in 0) elevated=(elevated=0) ;; *) elevated=(elevated=1); refused=spooler=1084 ;; esac
    fi
    case "$1" in
        0) want=(cleanboot=0 option=none shell=none MountMgr=running spooler=untried) ;;
        # themed=0: no visual style in Safe Mode, whatever the account chose (2026-11-12)
        1) want=(cleanboot=1 option=1 shell=none EventLog=running PlugPlay=running MountMgr=running NDIS=stopped nsiproxy=stopped "$refused" themed=0) ;;
        2) want=(cleanboot=2 option=2 shell=none EventLog=running PlugPlay=running MountMgr=running NDIS=running nsiproxy=running "$refused" themed=0) ;;
        cmd) want=(cleanboot=1 option=1 shell=1 EventLog=running PlugPlay=running MountMgr=running NDIS=stopped nsiproxy=stopped "$refused" themed=0) ;;
    esac
    want+=("${elevated[@]}")
    # an administrator's Safe Mode desktop (X11 or Wayland) runs with the system group, so that what it starts may
    # write the machine root, as an elevated program may
    if [ "${#elevated[@]}" -gt 0 ] && { [ "$1" = 1 ] || [ "$1" = 2 ]; }; then
        out=$(gsh "pid=\$(pgrep -u '$USER_NAME' -f 'explorer.exe .*/shell' | head -n 1); [ -n \"\$pid\" ] && echo egid=\$(awk '/^Gid:/ {print \$3}' /proc/\$pid/status) sys=\$(getent group wexsys | cut -d: -f3)" 30 2>/dev/null | grep '^egid=' | tail -n 1)
        echo "  desktop: $out"
        local egid=${out#egid=}; egid=${egid%% *}; local sys=${out##*sys=}
        [ -n "$egid" ] && [ "$egid" = "$sys" ] || fail "the administrator's Safe Mode desktop does not run elevated: $out"
    fi
    for bits in 32 64; do
        if [ "$1" = cmd ]; then
            run="timeout 150 env WINEDEBUG=err-all wine $PROBES/safeboot-probe$bits.exe > /tmp/wex-safeboot$bits.out 2>&1; echo wine-rc=\$?; tail -n 15 /tmp/wex-safeboot$bits.out"
        else
            run="rm -f /tmp/wex-safeboot$bits.log; python3 $HELPER --user $USER_NAME --wait --log-file /tmp/wex-safeboot$bits.log $PROBES/safeboot-probe$bits.exe >/dev/null; grep '^bits=' /tmp/wex-safeboot$bits.log"
        fi
        raw=$(gsh "$run" 180)
        out=$(grep '^bits=' <<< "$raw" | tail -n 1)
        echo "  probe: $out"
        if ! miss=$(kv_check "$out" "bits=$bits" "${want[@]}"); then
            sed 's/^/  | /' <<< "$raw" | tail -n 20
            fail "the $bits-bit probe: expected $miss: ${out:-no answer}"
        fi
    done
}

expect_prompt() {   # expect_prompt yes|no: an administrator's program asks for elevation ("runas"). In a normal start the consent window comes, and
                    # Escape refuses it (1223); in Safe Mode there is none and the program runs elevated (docs/SHARED_CHECKS.md, W9).
                    # Needs tierprobe64.exe in WEX_TEST_PROBES, an image that enforces elevation, and a test user who is an administrator
    local want=$1 i raw asked=no answer=none file=/var/lib/wineexplorer/machine/drive_c/windows/wex-runas.txt
    [ -n "$PROBE_DIR" ] && [ -f "$PROBE_DIR/tierprobe64.exe" ] || { [ "$PROMPT" = optional ] || fail "the prompt cannot be checked: no tierprobe64.exe"; echo "  prompt: not checked (no tierprobe64.exe)"; return 0; }
    raw=$(gsh "test -f /usr/local/share/wineexplorer/elevation.enable && /usr/local/libexec/wineexplorer/wex-is-admin '$USER_NAME' && echo prompt=applies" 30 2>/dev/null)
    grep -q '^prompt=applies' <<< "$raw" || { [ "$PROMPT" = optional ] || fail "the prompt cannot be checked: elevation is not enforced, or the user is no administrator"
             echo "  prompt: not checked (elevation is not enforced, or the user is no administrator)"; return 0; }
    # C:\windows of the machine root: only an elevated program can write there
    if [ "$want" = no ]; then
        # from the desktop, by Run: there is no broker in Safe Mode, the program is a child of the one that asks, and may write to the machine's
        # Windows folder only if that one may. The desktop may (expect_safeboot looks at its group); what $HELPER starts beside it may not
        "${V[@]}" key "$TEST" meta_l-r >/dev/null
        run_dialog_shows || { shot no-run; fail "Win+R did not open Run"; }
        "${V[@]}" type "$TEST" "Z:\\usr\\local\\libexec\\wex-tests\\tierprobe64.exe runas cmd.exe \"/c echo elevated> C:\\windows\\wex-runas.txt\""
        "${V[@]}" key "$TEST" ret >/dev/null
        for ((i = 0; i < 20; i++)); do
            raw=$(gsh "echo state asked=\$(pgrep -f '[c]onsent.exe' >/dev/null && echo yes || echo no) file=\$(test -e $file && echo yes || echo no)" 30 2>/dev/null | grep '^state ' | tail -n 1)
            [ "$raw" = "state asked=no file=no" ] || break
            sleep 2
        done
        echo "  prompt: ${raw#state }"
        [ "$raw" = "state asked=no file=yes" ] || { shot no-elevated; fail "Safe Mode: a program that asks for elevation did not start elevated without a prompt ($raw)"; }
        as_root "rm -f $file" 30 >/dev/null 2>&1 || true
        return 0
    fi
    gsh "rm -f /tmp/wex-runas.log; python3 $HELPER --user $USER_NAME --log-file /tmp/wex-runas.log $PROBES/tierprobe64.exe runas cmd.exe '/c echo elevated> C:\\windows\\wex-runas.txt' >/dev/null" >/dev/null \
        || fail "could not start the program that asks for elevation"
    for ((i = 0; i < 40; i++)); do
        raw=$(gsh "echo state asked=\$(pgrep -f '[c]onsent.exe' >/dev/null && echo yes || echo no) answer=\$(sed -n 's/^runas=//p' /tmp/wex-runas.log | tr -d '\\r' | tail -n 1) file=\$(test -e $file && echo yes || echo no)" 30 2>/dev/null \
            | grep '^state ' | tail -n 1)
        if [ "$asked" = no ] && [[ $raw == *"asked=yes"* ]]; then
            asked=yes; sleep 3; shot consent
            [[ $raw == *"file=no"* ]] || fail "the program ran before the consent window was answered"
            "${V[@]}" key "$TEST" esc >/dev/null
        fi
        answer=$(sed -n 's/.* answer=\([^ ]*\) .*/\1/p' <<< "$raw")
        [ -z "$answer" ] || break
        sleep 2
    done
    echo "  prompt: asked=$asked answer=${answer:-none} ${raw##* }"
    [ "$asked" = yes ] && [ "$answer" = error1223 ] && [[ $raw == *"file=no"* ]] || fail "a normal start: a program that asks for elevation did not get the consent window, or ran without it ($raw)"
}

shutdown_vm() { "${V[@]}" shutdown "$TEST" --timeout 180 >/dev/null || fail "no clean shutdown"; }

phase_safe() {
    menu_choice "$ROW_SAFE" "Safe Mode"
    logon_screen
    expect_state mode=safe default=wex-safemode.target nm=inactive timers=0 cron=inactive prefetch!=active
    expect_logonui_process
    expect_screen 640x480
    logon
    safe_desktop 400
    expect_screen 640x480
    expect_session_mode safe
    expect_safeboot 1
    expect_prompt no
    programs_32_64
    shutdown_vm
}

phase_safenet() {
    menu_choice "$ROW_SAFENET" "Safe Mode with Networking"
    logon_screen
    expect_state mode=safenet default=wex-safenet.target nm=active timers=0 cron=inactive prefetch!=active
    logon
    safe_desktop 400
    expect_screen 640x480
    expect_session_mode safenet
    expect_safeboot 2
    shutdown_vm
}

phase_safecmd() {
    menu_choice "$ROW_SAFECMD" "Safe Mode with Command Prompt"
    logon_screen
    expect_state mode=safecmd default=wex-safemode.target nm=inactive timers=0 cron=inactive prefetch!=active
    expect_screen 640x480
    logon
    recovery_console
    expect_safeboot cmd   # after the console check, which wants no wineserver
    shutdown_vm
}

recovery_console() {   # after logging on in Safe Mode with Command Prompt: the console, and no wineserver of the user's
    local out
    wait_text "Recovery Commands" 120 || fail "no recovery console after logging on"
    shot console
    # session 0's server runs in Safe Mode too (as on Windows), as its own account: not the user's Wine
    out=$(gsh 's0=$(sed -n "s/^session0_user=//p" /etc/wineexplorer/sysrun.conf 2>/dev/null); echo wineservers=$(ps -C wineserver -o user= | grep -cvx "${s0:-none}") xterms=$(pgrep -c xterm)' | grep '^wineservers=')
    echo "  $out"
    case "$out" in "wineservers=0 xterms="[1-9]*) ;; *) fail "expected the recovery console without Wine: $out" ;; esac
    # XP's shape (work order C6): 80 columns and at least 30 rows (36 at 640x480). The size of the shell's terminal;
    # images whose console predates the shape are reported, not failed.
    out=$(gsh 'grep -q -- -rightbar /usr/local/bin/wex-safe-terminal.sh && echo shape=yes; for p in $(pgrep -u "$USER" -f "bash --rcfile"); do t=$(readlink /proc/$p/fd/0); case "$t" in /dev/pts/*) echo "console=$(stty -F "$t" size | tr " " x)"; break ;; esac; done' \
        | grep -E '^(shape|console)=' | tr '\n' ' ')
    echo "  $out"
    case "$out" in
        *"shape=yes"*)
            case "$out" in
                *"console="[3-9][0-9]x80" "*|*"console="[1-9][0-9][0-9]x80" "*) ;;
                *) fail "the recovery console is not 80 columns by 30 rows or more: $out" ;;
            esac ;;
        *) echo "  (this image's recovery console predates its XP shape)" ;;
    esac
}

wayland_session() {   # on the Welcome screen: choose "WineExplorer (Wayland, preview)" in logonui.exe's session list
    # The list's small text: OCR reads "WineExplorer" but not always "(X11)", and it is the only such word there
    "${V[@]}" clicktext "$TEST" "WineExplorer" --timeout 15 >/dev/null 2>&1 \
        || fail "no session list on the Welcome screen"
    "${V[@]}" key "$TEST" down ret >/dev/null
    wait_text "Wayland" 10 || fail "the Wayland session could not be chosen"
    shot session
}

expect_wayland_screen() {   # Safe Mode's 640x480 in the Wayland session (work order C3): the session passes it to
                            # wexcomp (WEX_OUTPUT_MODE); images without that are reported, not failed
    if ! gsh 'grep -q WEX_OUTPUT_MODE /usr/local/bin/wine-explorer-wayland-session.sh && grep -q -a WEX_OUTPUT_MODE /usr/local/bin/wexcomp && echo c3w=yes' \
            | grep '^c3w=yes' >/dev/null; then
        echo "  (this image's Wayland session does not set 640x480 in Safe Mode)"
        return 0
    fi
    expect_screen 640x480
}

expect_compositor() {   # the logged-on session runs under wexcomp, the Wayland session's compositor
    local out
    out=$(gsh 'echo compositors=$(pgrep -c -u '"$USER_NAME"' -x wexcomp)' | grep '^compositors=')
    echo "  $out"
    case "$out" in "compositors="[1-9]*) ;; *) fail "the Wayland session's compositor is not running: $out" ;; esac
}

saved_session() {   # saved_session SESSION|restore: the test account's saved session on the stopped disk
                    # (AccountsService's XSession and ~/.dmrc), the earlier files kept in /root to put back (in its
                    # own directory, AccountsService would take a copy for an account)
    local acc dmrc keep
    attach rw || return 1
    acc=$MNT/var/lib/AccountsService/users/$USER_NAME
    dmrc=$MNT/home/$USER_NAME/.dmrc
    keep=$MNT/root/wex-test-saved-session
    if [ "$1" = restore ]; then
        [ -d "$keep" ] || { detach; return 0; }   # nothing saved, or put back already
        [ -f "$keep/accounts" ] && cp -a "$keep/accounts" "$acc"
        if [ -f "$keep/dmrc" ]; then cp -a "$keep/dmrc" "$dmrc"; else rm -f "$dmrc"; fi
        rm -rf "$keep"
    else
        [ -f "$acc" ] || { detach; return 1; }
        rm -rf "$keep" && mkdir -p "$keep" && cp -a "$acc" "$keep/accounts" || { detach; return 1; }
        [ ! -f "$dmrc" ] || cp -a "$dmrc" "$keep/dmrc"
        if grep -q '^XSession=' "$acc"; then sed -i "s/^XSession=.*/XSession=$1/" "$acc"; else echo "XSession=$1" >> "$acc"; fi
        [ ! -f "$dmrc" ] || sed -i "s/^Session=.*/Session=$1/" "$dmrc"
    fi
    detach
}

phase_waylandauto() {   # an automatic logon uses the account's saved session (no autologin-session): Wayland,
                        # saved on the stopped disk and put back afterwards. Only when named.
    saved_session wine-explorer-wayland || fail "cannot save the Wayland session for $USER_NAME"
    start_vm
    desktop 600
    expect_state mode=normal default=graphical.target nm=active timers!=0 cron=active prefetch!=inactive
    expect_compositor
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    saved_session restore || fail "cannot put the saved session back"
}

display_probe() {   # display_probe BITS [set W H [persist]]: Display Properties' view (WexDisplayGet/Set) from the
                    # logged-on session, one line "bits=... err=... current=WxH@mHz ..."
    local bits=$1 log=/tmp/wex-display$1.log
    shift
    gsh "rm -f $log; python3 $HELPER --user $USER_NAME --wait --log-file $log $PROBES/display-probe$bits.exe $* >/dev/null; grep '^bits=' $log" 120 \
        | grep '^bits=' | tail -n 1
}

phase_waylanddisplay() {   # Display Properties in the Wayland session: wexhost changes the compositor's real output
                           # mode (wlr-output-management), the 32-bit and the 64-bit program see it, and the next
                           # Wayland session restores the mode saved. Only when named; needs WEX_TEST_WINE and the
                           # display probes in WEX_TEST_PROBES.
    local out
    [ -f "$PROBE_DIR/display-probe64.exe" ] || fail "no display probe in WEX_TEST_PROBES"
    saved_session wine-explorer-wayland || fail "cannot save the Wayland session for $USER_NAME"
    start_vm
    desktop 600
    expect_compositor
    expect_screen 1280x800
    out=$(display_probe 64)
    echo "  $out"
    case "$out" in *" err=0 "*"current=1280x800@"*"1024x768"*) ;; *) fail "the 64-bit probe did not see the output's modes: $out" ;; esac
    out=$(display_probe 64 set 1024 768 persist)
    echo "  $out"
    case "$out" in *" set=0 err=0 "*"current=1024x768@"*) ;; *) fail "the output did not change to 1024x768: $out" ;; esac
    expect_screen 1024x768
    out=$(display_probe 32)
    echo "  $out"
    case "$out" in *" err=0 "*"current=1024x768@"*) ;; *) fail "the 32-bit probe did not see 1024x768: $out" ;; esac
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    # the next Wayland session starts the output at the mode saved
    start_vm
    desktop 600
    expect_compositor
    expect_screen 1024x768
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    display_profile remove || fail "cannot remove the display profile"
    saved_session restore || fail "cannot put the saved session back"
}

BOOT1="org.wineexplorer.Boot1 /org/wineexplorer/Boot1"

as_root() {   # as_root COMMAND [TIMEOUT]: COMMAND as root in the VM, through sudo with the test user's password
    gsh "printf '%s\\n' '$(cat "$PWFILE")' | sudo -S -p '' $1" "${2:-120}"
}

boot1_settings() {   # Startup and Recovery's settings through org.wineexplorer.Boot1, as the test user (no password):
                     # one line "settings Key=Value ...", sorted, a space in a value written as +. busctl waits up to two
                     # minutes (its default is 25 s, B161: a call under load ran past it) and what it printed instead of
                     # the settings goes to the log, so that a failure says why
    local raw
    raw=$(gsh "busctl --timeout=120 --system --json=short call $BOOT1 org.freedesktop.DBus.Properties GetAll s org.wineexplorer.Boot1 | python3 -c 'import json, sys; d = json.load(sys.stdin)[\"data\"][0]; print(\"settings\", *(k + \"=\" + str(v[\"data\"]).replace(\" \", \"+\") for k, v in sorted(d.items())))'" 150)
    grep -v '^settings ' <<<"$raw" | grep . | sed 's/^/  boot1 settings: /' >&2
    grep '^settings ' <<<"$raw" | tail -n 1
}

boot1_call() {   # boot1_call "METHOD SIGNATURE ARGS...": a call of org.wineexplorer.Boot1 as root; everything busctl printed
                 # goes to stdout, errors included (B161: the callers kept only the line they expected and reported "no
                 # answer" for a call that had timed out). busctl waits up to two minutes: its default of 25 s is shorter
                 # than a publish of a generation under load (Boot1's own callers wait longer)
    as_root "busctl --timeout=120 --system call $BOOT1 org.wineexplorer.Boot1 $1" 600
}

boot_id() {   # this start's boot ID, over the serial console (empty while the machine is down or starting)
    gsh 'cat /proc/sys/kernel/random/boot_id' 20 2>/dev/null | grep -E '^[0-9a-f-]{36}$' | tail -n 1
}

restarted() {   # restarted OLD_BOOT_ID SECONDS: a start with another boot ID answers on the serial console in time
    local end=$((SECONDS + $2)) id
    while [ "$SECONDS" -lt "$end" ]; do
        id=$(boot_id)
        [ -n "$id" ] && [ "$id" != "$1" ] && return 0
        sleep 5
    done
    return 1
}

expect_settings() {   # expect_settings Key=Value...: what boot1_settings reports
    local out kv
    out=$(boot1_settings)
    echo "  $out"
    for kv in "$@"; do
        case " $out " in *" $kv "*) ;; *) fail "Startup and Recovery's settings do not have $kv: ${out:-no answer}" ;; esac
    done
}

prompt_focus() {   # the password prompt is Explorer's window (wexhost's polkit agent), shown while System Properties
                   # has the keyboard: once (UEFI, 2026-11-12) the keys meant for it went to Startup and Recovery.
                   # A click on its text gives it the keyboard; the focus stays in its password box.
    "${V[@]}" clicktext "$TEST" "type an administrator" >/dev/null 2>&1 || true   # OCR reads "password,"
    "${V[@]}" move "$TEST" 1250 700 >/dev/null   # the pointer off the prompt's text again, for the next OCR
    sleep 1
}

password_diag() {   # password_diag NAME [journal]: what B178 needs when the prompt stays up with an empty box and no
                    # message (the keys reached neither the prompt nor polkit): the session (the compositor's process,
                    # the logind sessions), the X keyboard focus next to the active window, and the busiest processes with
                    # their wait channels; with "journal", the last 3 minutes of the journal too (the final failure
                    # only: the serial console is slow, and the retype should not wait long). Trimmed in the guest.
                    # Into $OUT/$PHASE-NAME-diag.txt, best effort.
    {
        echo "== session"
        as_root "sh -c 'pgrep -a -f wexcomp | head -3; loginctl list-sessions --no-legend | head -5'" 20
        echo "== X focus (getwindowfocus -f), then the active window"
        as_root "sh -c 'export DISPLAY=:0 XAUTHORITY=/var/run/lightdm/root/:0; xdotool getwindowfocus -f getwindowname; xdotool getwindowfocus -f getwindowpid; xdotool getactivewindow getwindowname'" 20
        echo "== processes"
        as_root "sh -c 'ps -eo pid,stat,pcpu,wchan:24,etime,comm --sort=-pcpu | head -30'" 20
        if [ "${2:-}" = journal ]; then
            echo "== journal"
            as_root "sh -c 'journalctl -b --since -3min --no-pager -o short-precise | tail -200'" 60
        fi
    } > "$OUT/$PHASE-$1-diag.txt" 2>&1 || true
}

phase_perf() {   # graphics performance, X11 session then the Wayland one (wexcomp): scripts/gfx-perf-probe.c (idle,
                 # animation and resize frame times) beside scripts/gfx-perf-sample.sh (CPU per process). Numbers only,
                 # nothing fails but a missing probe or a session that does not start; the results go to
                 # $OUT/perf-SESSION-*.txt. Only when named; needs gfx-perf-probe64.exe in WEX_TEST_PROBES.
    local session out
    [ -f "$PROBE_DIR/gfx-perf-probe64.exe" ] || fail "no gfx-perf-probe64.exe in WEX_TEST_PROBES"
    for session in x11 wayland; do
        if [ "$session" = wayland ]; then
            saved_session wine-explorer-wayland || fail "cannot save the Wayland session for $USER_NAME"
        fi
        start_vm
        desktop 600
        if [ "$session" = wayland ]; then expect_compositor; fi
        sleep 20   # the desktop settles: the first minute after logon is not what is measured
        gsh "rm -f /tmp/gfx-s.log /tmp/gfx-p.log; (nohup sh $PROBES/gfx-perf-sample.sh 45 /tmp/gfx-s.log >/dev/null 2>&1 &) ; sleep 1; python3 $HELPER --user $USER_NAME --wait --log-file /tmp/gfx-p.log $PROBES/gfx-perf-probe64.exe >/dev/null; echo probe-rc=\$?" 180 \
            | grep '^probe-rc=' | tail -n 1
        sleep 25
        gsh 'cat /tmp/gfx-p.log' 60 | tr -d '\r' | grep -E '^(composition|idle|animate|resize|done)' > "$OUT/perf-$session-frames.txt"
        gsh 'cat /tmp/gfx-s.log' 60 | tr -d '\r' | grep -E '^(t=|SAMPLEDONE)' > "$OUT/perf-$session-cpu.txt"
        echo "  $session:"
        sed 's/^/    /' "$OUT/perf-$session-frames.txt"
        shot "perf-$session"
        grep -q '^animate ' "$OUT/perf-$session-frames.txt" || fail "the $session session's probe printed no animation numbers"
        shutdown_vm
        wait_off 60 || fail "the VM did not power off"
        if [ "$session" = wayland ]; then saved_session restore || fail "cannot put the saved session back"; fi
    done
}

startrec_defaults() {   # the defaults: Automatically restart on, as on XP (the package's sysctl.d and system.conf.d files)
    local out
    expect_settings HasLoader=True HasOptions=True MenuTimeout=0 RecoveryEnabled=True RecoveryTimeout=30 AutoRestart=True \
        OperatingSystem=WineExplorer
    out=$(gsh 'echo panic=$(cat /proc/sys/kernel/panic)' | grep '^panic=' | tail -n 1)
    [ "$out" = "panic=10" ] || fail "kernel.panic is not 10 by default: ${out:-no answer}"
}

startrec_dialog() {   # the dialog: System Properties on its Advanced tab, then Settings under Startup and Recovery
    # (Sett&ings). Started by the shell, as a user would: polkit asks the agent of the caller's logind session, and a
    # program the serial console starts (session-run.py) belongs to the console's session, which has none. Win+Pause
    # (Explorer's hot key, as on XP) opens System Properties on General; Ctrl+Tab goes on to Computer Name, Hardware
    # and Advanced. (Wine's Run before 68ab2d5dab3 could not: it took what is typed as one file name, so "control
    # sysdm.cpl,,3" was not found, and it had no verb for a .cpl file. Win+Pause also works on older images.)
    # The windows by their titles (window probe); which tab shows, and what the dialog holds, by OCR.
    local out
    "${V[@]}" key "$TEST" meta_l-pause >/dev/null
    wait_window '^System Properties$' 60 "Computer Name" || { shot no-sysdm; fail "Win+Pause did not open System Properties"; }
    wait_text "Computer Name" 20 || { shot no-sysdm; fail "System Properties did not draw its tabs"; }
    "${V[@]}" key "$TEST" ctrl-tab ctrl-tab ctrl-tab >/dev/null
    wait_text "Environment Variables" 30 || { shot no-advanced; fail "Ctrl+Tab did not reach System Properties' Advanced tab"; }
    "${V[@]}" key "$TEST" alt-i >/dev/null
    wait_window '^Startup and Recovery$' 30 "Default operating system" \
        || { shot no-startrec; fail "the Startup and Recovery dialog did not open"; }
    # the group boxes' frame lines cut their titles for OCR ("tem startup"), so check what is inside them; both
    # thresholds, three tries, before a line counts as missing
    local try want missing
    for try in 1 2 3; do
        out=$({ "${V[@]}" text "$TEST"; "${V[@]}" text "$TEST" --white; } 2>/dev/null | tr '\n' ' ')
        missing=
        for want in "recovery options when needed" "Automatically restart" "Write debugging information"; do
            case "$out" in *"$want"*) ;; *) missing="$missing, $want" ;; esac
        done
        [ -z "$missing" ] && break
        sleep 2
    done
    shot dialog
    [ -z "$missing" ] || fail "the dialog's text lacks${missing#,} (OCR)"
    echo "  dialog: System startup, System failure, Automatically restart"
}

startrec_password() {   # OK with a change asks for an administrator's password (wexhost's polkit agent). Cancelled,
                        # the dialog stays open with no message (Boot1's Cancelled); the Administrator's password then
                        # saves the change.
    local out try
    # the pointer off the prompt: it opens at the screen's centre, where the pointer covered "administrator password"
    # for OCR (batch 1173, every run)
    "${V[@]}" move "$TEST" 1250 700 >/dev/null
    "${V[@]}" key "$TEST" alt-t >/dev/null   # Time to display list of operating systems: on, 30 seconds
    "${V[@]}" key "$TEST" ret >/dev/null
    wait_text "type an administrator password" 60 || { shot no-password; fail "OK did not ask for an administrator's password"; }
    shot password
    prompt_focus
    "${V[@]}" key "$TEST" esc >/dev/null
    wait_window '^Startup and Recovery$' 10 "Default operating system" \
        || { shot cancelled; fail "cancelling the password closed Startup and Recovery"; }
    out=$("${V[@]}" text "$TEST" | tr '\n' ' ')
    case "$out" in *"not authorized"*|*"denied"*|*"could not"*) shot cancelled; fail "cancelling the password showed an error: $out" ;; esac
    echo "  password cancelled: the dialog stays open, with no message"
    "${V[@]}" key "$TEST" ret >/dev/null
    wait_text "type an administrator password" 60 || { shot no-password-2; fail "the second OK did not ask for a password"; }
    prompt_focus
    "${V[@]}" key "$TEST" shift-tab >/dev/null   # the account list: the Administrator account
    "${V[@]}" type "$TEST" a
    "${V[@]}" key "$TEST" tab >/dev/null
    for try in 1 2; do   # once (UEFI, 2026-11-13) a key of the 16 was lost and the prompt said the password is
                         # incorrect, keeping the account and emptying its password box: typed once more
        "${V[@]}" type "$TEST" "$(cat "$ADMIN_PWFILE")"
        "${V[@]}" key "$TEST" ret >/dev/null
        # PAM, then the change; both close: the dialog's window goes (window probe), or the prompt says why not
        window_gone '^Startup and Recovery$' 30
        case $? in
            0) out=closed; break ;;
            2) sleep 10   # an image without the probe: OCR, as before
               out=$("${V[@]}" text "$TEST" | tr '\n' ' ')
               case "$out" in *"Default operating system"*) ;; *) out=closed; break ;; esac ;;
        esac
        out=$("${V[@]}" text "$TEST" | tr '\n' ' ')
        # a lost key (the password's or Return) can also leave the prompt up with no message (UEFI, 2026-11-22)
        case "$try$out" in 1*"password is incorrect"*|1*"type an administrator password"*) ;; *) break ;; esac
        echo "  (the prompt took the typed password as incorrect or stayed up; typing it once more)"
        shot password-retyped
        password_diag password-retyped
        prompt_focus
    done
    [ "$out" = closed ] || { shot still-open; password_diag still-open journal; fail "Startup and Recovery stayed open after the password"; }
    expect_settings MenuTimeout=30 AutoRestart=True
    echo "  the Administrator's password saved a 30-second menu"
}

startrec_refused() {   # anyone reads the settings; a change without a password is refused (polkit, auth_admin_keep)
    local out
    out=$(gsh "busctl --system call $BOOT1 org.wineexplorer.Boot1 Apply ububb 5 true 7 false false 2>&1; echo rc=\$?" | tr '\n' ' ')
    echo "  without a password: $out"
    case "$out" in *NotAuthorized*rc=[1-9]*|*"not authorized"*rc=[1-9]*) ;; *) fail "a change without a password was not refused: $out" ;; esac
}

startrec_panic_waits() {   # Automatically restart off: a kernel panic waits (no new start in 75 seconds).
    # The firmware may leave a hardware watchdog running, which the kernel feeds until it panics: OVMF leaves the q35
    # chipset's TCO counting, and it restarted the computer 45 to 60 seconds after a panic whatever kernel.panic said
    # (2026-11-12; with the watchdog stopped the panic waited). That restart is the platform's, so it is stopped first
    # (a magic close: "V", then close).
    local id
    as_root "sh -c 'for w in /dev/watchdog[0-9]*; do [ -c \$w ] && printf V > \$w; done; true'" >/dev/null 2>&1
    id=$(boot_id)
    [ -n "$id" ] || fail "no boot ID"
    as_root "sh -c 'echo c > /proc/sysrq-trigger'" 10 >/dev/null 2>&1
    restarted "$id" 75 && { shot panic-restarted; fail "a kernel panic restarted the computer with Automatically restart off"; }
    shot panic-waits
    echo "  Automatically restart off: a kernel panic waited"
}

startrec_menu_shows() {   # the loader's menu without a key (its own screen, OCR)
    wait_text "Advanced Options" 60 || { shot no-menu; menu_capture; fail "Vintner Boot's menu did not show by itself"; }
    shot menu-timeout
    echo "  the boot menu showed without a key"
    [ "${WEX_MENU_CAPTURE:-0}" = 1 ] && menu_capture   # opt-in: the capture of a passing start, to check it (off by default)
    return 0
}

startrec_option() {   # startrec_option yes|no: /proc/cmdline has the published kernel option, or not
    if gsh 'cat /proc/cmdline' | grep 'wextest.d5=1' >/dev/null; then
        [ "$1" = yes ] || fail "the kernel option is still there"
        echo "  /proc/cmdline has wextest.d5=1"
    else
        [ "$1" = no ] || fail "the new generation does not have the kernel option"
    fi
}

startrec_no_menu() {   # the restored generation starts without the menu
    ! wait_text "Advanced Options" 25 || { shot menu-left; fail "the boot menu still shows after the timeout went back to 0"; }
}

startrec_restarts() {   # startrec_restarts panic|crash: with the package's defaults (Automatically restart on), Linux's
                        # two system failures restart the computer
    local id
    id=$(boot_id)
    [ -n "$id" ] || fail "no boot ID"
    if [ "$1" = panic ]; then
        as_root "sh -c 'echo c > /proc/sysrq-trigger'" 10 >/dev/null 2>&1
        restarted "$id" 600 || { shot panic-no-restart; fail "a kernel panic did not restart the computer"; }
    else
        as_root 'kill -SEGV 1' 10 >/dev/null 2>&1
        restarted "$id" 600 || { shot crash-no-restart; fail "a crash of systemd did not restart the computer"; }
    fi
    desktop 600
    case "$1" in
        panic) echo "  a kernel panic restarted the computer" ;;
        crash) echo "  a crash of systemd (PID 1) restarted the computer" ;;
    esac
}

startrec_restore() {   # the files the phase's settings changed, back as they were, on the stopped disk (its state in
                       # $OUT/startrec-restore, written before the first change; removed once they are back)
    local state saved= crashdir=
    state=$(cat "$OUT/startrec-restore" 2>/dev/null) || return 0
    case " $state " in *" saved=1 "*) saved=1 ;; esac
    case " $state " in *" crashdir=1 "*) crashdir=1 ;; esac
    attach rw || return 1
    rm -f "$MNT/etc/wineexplorer/boot.conf" "$MNT/etc/sysctl.d/90-wineexplorer-recovery.conf" \
        "$MNT/etc/systemd/system.conf.d/90-wineexplorer-recovery.conf"
    [ -n "$crashdir" ] || rmdir "$MNT/etc/systemd/system.conf.d" 2>/dev/null
    if [ -n "$saved" ]; then cp -p "$OUT/startrec-cmdline" "$MNT/etc/kernel/cmdline"; else rm -f "$MNT/etc/kernel/cmdline"; fi
    detach
    rm -f "$OUT/startrec-restore"
}

phase_startrec() {   # Startup and Recovery (sysdm.cpl, work order D5): see the header. The checks are subresults; the
                     # changes the phase makes (as root, on the stopped disk) and their restoration are not: a failure
                     # there ends the phase, since it would leave the boot storage or /etc changed.
    local out options saved= crashdir=
    attach ro || fail "cannot mount the overlay"
    if [ -f "$MNT/etc/kernel/cmdline" ]; then cp -p "$MNT/etc/kernel/cmdline" "$OUT/startrec-cmdline"; saved=1; fi
    [ -d "$MNT/etc/systemd/system.conf.d" ] && crashdir=1
    [ -x "$MNT/usr/local/sbin/wex-boot1" ] || { detach; fail "this image has no wex-boot1 (Startup and Recovery)"; }
    [ -f "$MNT/usr/lib/sysctl.d/90-wineexplorer-recovery.conf" ] \
        || { detach; fail "this image has no default for Automatically restart"; }
    detach
    start_vm
    desktop 600
    subresult defaults startrec_defaults
    options=$(boot1_settings | sed -n 's/.* Options=\([^ ]*\).*/\1/p' | tr '+' ' ')
    subresult dialog startrec_dialog
    needs password dialog && subresult password startrec_password
    # whatever is left open: the dialog, the prompt, System Properties
    close_window esc '^Startup and Recovery$'
    close_window esc '^System Properties$'
    subresult refused startrec_refused
    # as root: a 20-second menu, a 7-second countdown, Automatically restart off, and a kernel option. Not 5 seconds:
    # the check looks at the screen every 3 seconds at best (two OCR runs and a pause), and on a loaded host a menu of
    # 5 seconds can come and go between two looks (B305, batch 1258)
    as_root 'id -u' | grep -x 0 >/dev/null || fail "sudo does not work for $USER_NAME"
    # from here until startrec_restore the phase's own changes are on the disk: a failure in between leaves them to
    # the main loop, which puts them back on the stopped disk before comparing /etc
    printf 'saved=%s crashdir=%s\n' "$saved" "$crashdir" > "$OUT/startrec-restore"
    boot1_call "Apply ububb 20 true 7 false false"
    raw=$(boot1_call "SetOptions sb '$options wextest.d5=1' false")
    out=$(grep '^bu ' <<<"$raw" | tail -n 1)
    echo "  options published: $out"
    case "$out" in "bu true "[1-9]*) ;; *) fail "the kernel option was not published: ${out:-no answer (${raw:-nothing was printed})}" ;; esac
    expect_settings MenuTimeout=20 RecoveryTimeout=7 AutoRestart=False
    out=$(gsh 'echo files: $(grep -h ^recovery_timeout= /etc/wineexplorer/boot.conf) panic=$(cat /proc/sys/kernel/panic) $(grep -h ^CrashAction= /etc/systemd/system.conf.d/90-wineexplorer-recovery.conf)' \
        | grep '^files:' | tail -n 1)
    echo "  $out"
    [ "$out" = "files: recovery_timeout=7 panic=0 CrashAction=freeze" ] || fail "boot.conf, kernel.panic or CrashAction not as set: $out"
    subresult panic-waits startrec_panic_waits
    "${V[@]}" stop "$TEST" >/dev/null 2>&1
    wait_off 60 || fail "the VM did not power off"
    # the next start: the loader's menu without a key, then the default after 20 seconds, with the option
    menu_before   # a copy of the variable store (UEFI), for the capture of a menu that does not show
    start_vm
    subresult menu-timeout startrec_menu_shows
    desktop 600
    subresult option startrec_option yes
    # back as it was
    boot1_call "Apply ububb 0 true 30 true false"
    raw=$(boot1_call "SetOptions sb '$options' false")
    out=$(grep '^bu ' <<<"$raw" | tail -n 1)
    case "$out" in "bu true "[1-9]*) ;; *) fail "the options were not put back: ${out:-no answer (${raw:-nothing was printed})}" ;; esac
    expect_settings MenuTimeout=0 RecoveryEnabled=True RecoveryTimeout=30 AutoRestart=True
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    startrec_restore || fail "cannot mount the overlay"
    # the restored generation starts without the menu, and counts
    start_vm
    subresult no-menu startrec_no_menu
    desktop 600
    subresult option-gone startrec_option no
    subresult autorestart startrec_defaults
    if subresult panic-restarts startrec_restarts panic; then
        subresult crash-restarts startrec_restarts crash
    else
        needs crash-restarts panic-restarts
    fi
    if [ -z "$SUBRESULTS_FAILED" ]; then
        shutdown_vm
    else   # a failed restart can leave the machine hung
        "${V[@]}" shutdown "$TEST" --timeout 120 >/dev/null 2>&1 || "${V[@]}" stop "$TEST" >/dev/null 2>&1
    fi
    subresults_end
}

shell_keys_check() {   # shell_keys_check x11|wayland|xwayland: with a Linux program on the keyboard, the shell's keys
                       # still reach Explorer (wexhost's shellkeys.c, through x11wm.c's grabs or the compositor's,
                       # v15): Win+R opens Run, Ctrl+Esc the Start menu. The program shows "WEX-PC": xterm's prompt
                       # on X11 and, in the Wayland session, through XWayland (xwayland); zenity, a native Wayland
                       # program that Explorer does not host (wayland)
    local program="xterm -title wexkeys"
    [ "$1" = wayland ] && program="zenity --info --title wexkeys --text WEX-PC"
    gsh "python3 $HELPER --user $USER_NAME --native $program >/dev/null; echo started" 30 | grep '^started' >/dev/null \
        || fail "cannot start the Linux program in the session"
    if ! wait_text "WEX-PC" 60; then
        gsh "tail -n 20 /tmp/wex-program-check-$USER_NAME.log" 30 | sed 's/^/  | /'
        fail "the Linux program did not appear"
    fi
    if [ "$1" = xwayland ]; then
        # xterm takes any WM_PROTOCOLS message for WM_DELETE_WINDOW. The compositor's _NET_WM_PING to each new X
        # window (labwc before upstream's d20d5675) made it hang up its shell within a second of appearing.
        sleep 10
        gsh "pgrep -c -x xterm" 30 | grep '^[1-9]' >/dev/null || { shot xterm-gone; fail "xterm under XWayland closed by itself"; }
        echo "  xwayland: xterm still open after 10 seconds"
    fi
    sleep 3
    shot program
    "${V[@]}" key "$TEST" meta_l-r >/dev/null
    run_dialog_shows || { shot no-run; fail "Win+R with the Linux program on the keyboard did not open Run"; }
    shot run
    "${V[@]}" key "$TEST" esc >/dev/null
    sleep 2
    "${V[@]}" key "$TEST" ctrl-esc >/dev/null
    # "Control Panel": OCR misses the white "Log Off" on the Start menu's blue bar
    wait_text "Control Panel" 20 || { shot no-start; fail "Ctrl+Esc with the Linux program on the keyboard did not open the Start menu"; }
    shot start-menu
    "${V[@]}" key "$TEST" esc >/dev/null
    sleep 1
    echo "  shell keys: Win+R opened Run, Ctrl+Esc the Start menu, with ${program%% *} on the keyboard"
}

lock_check() {   # Win+L with the Linux program on the keyboard locks as on XP with fast user switching: the display
                 # manager's Welcome screen (LightDM Seat.Lock, the same in both sessions); logging on again returns
                 # to the same session, the program still there
    "${V[@]}" clicktext "$TEST" "WEX-PC" --timeout 10 >/dev/null 2>&1 || true   # the program has the keyboard
    sleep 1
    "${V[@]}" key "$TEST" meta_l-l >/dev/null
    logon_screen
    shot locked
    logon
    # the click left the pointer on "WEX-PC" (zenity's I-beam hides a letter from OCR), so the title counts as well
    local t=0 back=
    while [ "$t" -lt 120 ]; do
        if wait_text "WEX-PC" 10 || wait_text "wexkeys" 5; then back=1; break; fi
        t=$((t + 15))
    done
    [ -n "$back" ] || { shot no-return; fail "logging on again did not return to the session with the program"; }
    shot unlocked
    echo "  lock: Win+L showed the Welcome screen, and logging on returned to the session"
}

phase_shellkeys() {   # the shell's keys over a Linux program in the X11 session, and Win+L. Only when named.
    start_vm
    desktop 600
    shell_keys_check x11
    lock_check
    shutdown_vm
}

phase_waylandshellkeys() {   # the same in the Wayland session (wexcomp v15 and this wexhost: WEX_TEST_WINE), over
                             # zenity and over xterm through XWayland. Only when named.
    saved_session wine-explorer-wayland || fail "cannot save the Wayland session for $USER_NAME"
    start_vm
    desktop 600
    expect_compositor
    shell_keys_check wayland
    gsh "pkill -x zenity; echo closed" 30 | grep '^closed' >/dev/null || fail "cannot close zenity"
    sleep 2
    shell_keys_check xwayland
    lock_check
    expect_compositor
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    saved_session restore || fail "cannot put the saved session back"
}

phase_waylandshellrestart() {   # see the header: Notepad survives the shell's restart in the Wayland session
    local old new
    saved_session wine-explorer-wayland || fail "cannot save the Wayland session for $USER_NAME"
    start_vm
    desktop 600
    expect_compositor
    "${V[@]}" key "$TEST" meta_l-r >/dev/null
    run_dialog_shows || { shot no-run; fail "Win+R did not open Run"; }
    "${V[@]}" type "$TEST" "notepad"
    "${V[@]}" key "$TEST" ret >/dev/null
    wait_text "Untitled - Notepad" 60 || { shot no-notepad; fail "Notepad did not open"; }
    # Notepad covers the desktop icons (Recycle Bin): from here the desktop is looked for by the taskbar's Start button
    DESKTOP_TEXT=start
    old=$(gsh 'pgrep -u "$USER" -f "C:.windows.system32.explorer.exe /shell" | tail -1' | tr -d '\r' | grep -E '^[0-9]+$' | sed -n 1p)
    [ -n "$old" ] || fail "no explorer of $USER_NAME to kill"
    gsh 'pkill -9 -u "$USER" -f "C:.windows.system32.explorer.exe /shell"; true' >/dev/null
    sleep 5
    desktop 120 || fail "the shell did not come back after kill -9 (the supervisor's restart)"
    new=$(gsh 'pgrep -u "$USER" -f "C:.windows.system32.explorer.exe /shell" | tail -1' | tr -d '\r' | grep -E '^[0-9]+$' | sed -n 1p)
    [ -n "$new" ] && [ "$new" != "$old" ] || fail "no new explorer after the restart (old $old, new ${new:-none})"
    echo "  explorer $old killed, now $new"
    gsh 'pgrep -u "$USER" -f "notepad.exe" >/dev/null && echo notepad=running' | grep '^notepad=running' >/dev/null ||
        fail "Notepad ended with the shell"
    wait_text "Untitled - Notepad" 20 || { shot notepad-gone; fail "Notepad's window is gone after the shell's restart"; }
    "${V[@]}" key "$TEST" ctrl-o >/dev/null
    if ! open_dialog_shows; then
        # which it is: the keys do not reach the survivor (focus: the compositor's keyboard focus is not Notepad's after
        # the restart), or it cannot make a window. A click into its text area gives it the focus; a menu command then
        # shows whether it can create the dialog.
        shot no-dialog
        echo "  Ctrl+O opened no dialog right after the restart; clicking into Notepad, then Ctrl+O again"
        "${V[@]}" click "$TEST" 300 250 >/dev/null
        sleep 1
        "${V[@]}" key "$TEST" ctrl-o >/dev/null
        if open_dialog_shows; then
            echo "  NOTE: the dialog opened after a click: the keyboard focus was not Notepad's after the shell's restart"
            shot notepad-dialog-after-click
        else
            shot no-dialog-after-click
            fail "Notepad opens no dialog after the shell's restart, with or without a click (a window cannot be created, or no input)"
        fi
    fi
    shot notepad-dialog
    "${V[@]}" key "$TEST" esc >/dev/null
    expect_compositor
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    saved_session restore || fail "cannot put the saved session back"
}

phase_waylandsafe() {   # work order A3
    menu_choice "$ROW_SAFE" "Safe Mode"
    logon_screen
    wayland_session
    logon
    safe_desktop 400
    expect_session_mode safe
    expect_compositor
    expect_wayland_screen
    expect_safeboot 1
    shutdown_vm
}

phase_waylandcmd() {   # work order A3: the recovery console replaces the shell inside the compositor
    menu_choice "$ROW_SAFECMD" "Safe Mode with Command Prompt"
    logon_screen
    wayland_session
    logon
    recovery_console
    expect_compositor
    expect_wayland_screen
    shutdown_vm
}

menu_record() {   # whether the Advanced Options menu's record of a start that counts is there (record=yes|no)
    gsh 'if [ -e /var/lib/wineexplorer/menu-start ]; then echo record=yes; else echo record=no; fi' \
        | grep '^record=' | tail -n 1
}

menu_starts_count() {   # whether this image's menu counts its starts as XP does (2026-11-12)
    gsh 'grep -q menu-start /usr/local/sbin/wex-advanced-options && echo counts=yes' | grep '^counts=yes' >/dev/null
}

phase_vgafailed() {   # a start through the menu counts as on XP (2026-11-12): Enable VGA Mode reset before the logon
                      # screen brings the failure screen at the next start, which, left to its countdown, counts and
                      # removes the menu's record. The main loop holds the logon screen back (delay_logon).
                      # Only when named.
    local out
    menu_choice "$ROW_VGA" "Enable VGA Mode"
    sleep 15
    wait_serial 150 || fail "the serial console did not answer"
    menu_starts_count || { echo "  (this image's menu counts no start)"; shutdown_vm; return 0; }
    out=$(menu_record)
    echo "  during the VGA start: $out"
    [ "$out" = record=yes ] || fail "the VGA start through the menu was not recorded"
    "${V[@]}" reset "$TEST" >/dev/null || fail "the Reset button did not work"
    echo "  reset before the logon screen"
    VIA_MENU=   # the next start is the generation's own
    failure_screen
    desktop 600   # the countdown chooses Start Normally
    expect_check
    out=$(menu_record)
    echo "  after the next start: $out"
    [ "$out" = record=no ] || fail "the menu's record stayed after a successful start"
    shutdown_vm
}

end_display_session() {   # log the test account off: logind lets an account end its own session; the automatic logon
                          # does not come back, so LightDM shows the Welcome screen
    gsh 'loginctl terminate-session "$(loginctl show-user "$USER" -p Display --value)"; echo ended' 30 \
        | grep '^ended' >/dev/null || fail "cannot end the desktop session"
}

phase_waylandlogon() {   # the Welcome screen's session list follows the account clicked (logonui, 2026-11-12): an
                         # account whose saved session is Wayland, logging on there without touching the list, gets
                         # Wayland. Only when named; needs WEX_TEST_WINE (this logonui and wexhost).
    saved_session wine-explorer-wayland || fail "cannot save the Wayland session for $USER_NAME"
    start_vm
    desktop 600
    expect_compositor
    end_display_session
    logon_screen
    logon
    desktop 600
    expect_compositor
    echo "  Welcome screen: the Wayland account logged on to Wayland without a choice in the list"
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    saved_session restore || fail "cannot put the saved session back"
}

phase_waylandxlock() {   # wexcomp ends XWayland before its X display's lock goes (2026-11-12): XWayland held stopped,
                         # the compositor alone ended; the session then ends by itself (Wine loses its compositor),
                         # and LightDM, whose greeter's X server must find a free display, shows the Welcome screen
                         # without restarting. Only when named; needs WEX_TEST_WINE (this wexcomp).
    local out restarts
    saved_session wine-explorer-wayland || fail "cannot save the Wayland session for $USER_NAME"
    start_vm
    desktop 600
    expect_compositor
    gsh "python3 $HELPER --user $USER_NAME --native xterm -title wexkeys >/dev/null; echo started" 30 | grep '^started' >/dev/null \
        || fail "cannot start xterm in the session"
    wait_text "WEX-PC" 60 || fail "xterm did not appear (XWayland)"
    restarts=$(gsh 'echo restarts=$(systemctl show -p NRestarts --value lightdm.service)' | grep '^restarts=' | tail -n 1)
    out=$(gsh 'x=$(pgrep -u "$USER" -x Xwayland); c=$(pgrep -u "$USER" -o -x wexcomp); l=$(ls /tmp/.X*-lock | tr -s "[:space:]" " "); [ -n "$x" ] && [ -n "$c" ] && kill -STOP $x && kill -TERM $c && echo "held=$x compositor=$c locks=$l"' 30 \
        | grep '^held=' | tail -n 1)
    echo "  $out"
    [ -n "$out" ] || fail "cannot hold XWayland and end the compositor"
    logon_screen
    out=$(gsh 'echo restarts=$(systemctl show -p NRestarts --value lightdm.service) xwayland=$(pgrep -c -u "$USER" -x Xwayland)' \
        | grep '^restarts=' | tail -n 1)
    echo "  before: $restarts; after: $out"
    [ "${out%% *}" = "$restarts" ] || fail "LightDM restarted after the compositor ended: $restarts, then $out"
    gsh 'pkill -CONT -u "$USER" -x Xwayland; pkill -u "$USER" -x Xwayland; echo done' 30 >/dev/null
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    saved_session restore || fail "cannot put the saved session back"
}

phase_waylandfallback() {   # X11 is the fallback (2026-11-12): with wexcomp broken (the main loop replaces it), a
                            # Wayland account's session ends at once and saves X11, so the Welcome screen's next logon
                            # is X11. Only when named; needs WEX_TEST_WINE (this logonui and wexhost).
    local out
    saved_session wine-explorer-wayland || fail "cannot save the Wayland session for $USER_NAME"
    start_vm
    logon_screen   # the automatic logon's session ended at once
    logon
    desktop 600
    out=$(gsh 'echo compositors=$(pgrep -c -u "$USER" -x wexcomp) xservers=$(pgrep -c -x Xorg)' | grep '^compositors=' | tail -n 1)
    echo "  $out"
    case "$out" in "compositors=0 xservers="[1-9]*) ;; *) fail "expected the X11 session after the fallback: $out" ;; esac
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    attach ro || fail "cannot mount the disk"
    out=$(sed -n 's/^XSession=//p' "$MNT/var/lib/AccountsService/users/$USER_NAME")
    detach
    echo "  saved session after the fallback: ${out:-none}"
    [ "$out" = wine-explorer ] || fail "the fallback did not save the X11 session: ${out:-none}"
    saved_session restore || fail "cannot put the saved session back"
}

phase_nowine() {   # /usr/local/bin/wine is hidden for this boot (the main loop does it)
    menu_choice "$ROW_SAFECMD" "Safe Mode with Command Prompt"
    logon_screen_gtk
    expect_state mode=safecmd default=wex-safemode.target nm=inactive timers=0 cron=inactive prefetch!=active
    expect_black_greeter
    expect_screen 640x480
    logon_gtk
    recovery_console
    shutdown_vm
}

phase_bootlog() {
    local before after='' _
    before=$(cat "$OUT/before-$PHASE.txt.ntbtlog")
    menu_choice "$ROW_BOOTLOG" "Enable Boot Logging"
    desktop 600
    expect_state mode=normal default=graphical.target nm=active timers!=0 cron=active prefetch!=inactive
    for _ in $(seq 1 12); do
        after=$(gsh "iconv -f UTF-16 -t UTF-8 $NTBTLOG | grep -c 'Loaded driver'" | grep -x '[0-9]*' | tail -n 1)
        [ -n "$after" ] && [ "$after" -gt "$before" ] && break
        sleep 5
    done
    echo "  ntbtlog.txt driver lines: $before before, ${after:-none} after"
    [ -n "$after" ] && [ "$after" -gt "$before" ] || fail "ntbtlog.txt gained no driver lines"
    expect_session_mode normal
    shutdown_vm
}

phase_debugmode() {   # work order D4: see the header
    local out lines
    menu_choice "$ROW_DEBUG" "Debugging Mode"
    desktop 600
    out=$("${V[@]}" listen "$TEST" 20)
    printf '%s\n' "$out" > "$OUT/$PHASE-serial.txt"
    # journald's forwarded lines: "[timestamp] unit[pid]: message", among them systemd's own at debug level
    lines=$(grep -c -E '^\[ *[0-9]' <<< "$out")
    echo "  serial port: $lines journal lines in 20 seconds"
    [ "$lines" -ge 5 ] || { shot quiet; fail "Debugging Mode sent no journal to the serial port ($lines lines)"; }
    shutdown_vm
    start_vm   # the next ordinary start: the /run drop-in is gone with the start
    desktop 600
    out=$(gsh 'test -e /run/systemd/journald.conf.d/90-wineexplorer-debug.conf && echo present || echo absent')
    case "$out" in *absent*) ;; *) fail "the next start still sends the journal to the serial port: $out" ;; esac
    echo "  next start: no debug output on the serial port, and its logon works"
    shutdown_vm
}

display_profile() {   # display_profile set|remove: the test account's saved display mode, on the stopped disk
    local entry home owner
    attach rw || return 1
    entry=$(awk -F: -v u="$USER_NAME" '$1 == u { print $3 ":" $4 " " $6; exit }' "$MNT/etc/passwd")
    owner=${entry%% *}; home=${entry#* }
    if [ -z "$entry" ] || [ ! -d "$MNT$home" ]; then detach; return 1; fi
    if [ "$1" = set ]; then
        # wexhost's format (src/dlls/wexhost/display.c): width, height, refresh in mHz, the X mode's name
        install -d -o "${owner%:*}" -g "${owner#*:}" -m 700 "$MNT$home/.config" "$MNT$home/.config/wineexplorer" &&
            printf '%s\n' '1024 768 60000 1024x768' > "$MNT$home/.config/wineexplorer/display" &&
            chown "$owner" "$MNT$home/.config/wineexplorer/display" || { detach; return 1; }
    else
        rm -f "$MNT$home/.config/wineexplorer/display"
    fi
    detach
}

lastgood_time() {   # the saved control set's modification time on the stopped disk, 0 without one
    local t
    attach ro || return 1
    t=$(stat -c %Y "$MNT$LASTGOOD_DIR/controlset.reg" 2>/dev/null) || t=0
    detach
    echo "$t"
}

phase_vga() {   # work order D2: Enable VGA Mode, a normal start at 640x480 that skips the saved display mode. As on XP it
                # counts (2026-11-12): it saves the last known good configuration, and the menu's record goes.
    local out before after counts=
    before=$(lastgood_time) || fail "cannot read the disk"
    display_profile set || fail "cannot save a display profile for $USER_NAME"
    menu_choice "$ROW_VGA" "Enable VGA Mode"
    desktop 600
    expect_state mode=normal default=graphical.target nm=active timers!=0 cron=active prefetch!=inactive
    expect_session_mode normal
    out=$(gsh 'echo option=$(cat /run/wineexplorer/bootoption 2>/dev/null || echo none)' | grep '^option=' | tail -n 1)
    echo "  $out"
    [ "$out" = option=vga ] || fail "expected the start option vga: ${out:-no answer}"
    expect_screen 640x480
    shot desktop-vga
    if menu_starts_count; then
        counts=1
        expect_check
        out=$(menu_record)
        echo "  $out"
        [ "$out" = record=no ] || fail "the menu's record stayed after the VGA start succeeded"
    else
        echo "  (this image's menu counts no start)"
    fi
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    if [ -n "$counts" ]; then
        after=$(lastgood_time) || fail "cannot read the disk"
        [ "$after" -gt "$before" ] || fail "the VGA start did not save the last known good configuration ($before, $after)"
        echo "  the VGA start saved the last known good configuration"
    fi
    # the next normal start has its saved mode back: VGA Mode's 640x480 is not kept
    VIA_MENU=   # the generation's own start, not the variant's
    start_vm
    desktop 600
    expect_screen 1024x768
    shot desktop-next
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    display_profile remove || fail "cannot remove the display profile"
}

phase_startnormal() {
    open_menu   # which opens on Start Normally
    select_row "$ROW_NORMALLY"
    shot highlight
    "${V[@]}" key "$TEST" ret >/dev/null
    desktop 600
    expect_state mode=normal default=graphical.target nm=active timers!=0 cron=active prefetch!=inactive
    expect_check
    expect_session_mode normal
    shutdown_vm
}

phase_journal() {   # the journal bridge, in a normal start: see the header
    local out i desc text store=/var/lib/wineexplorer/machine/drive_c/windows/system32/config/SysEvent.evt
    start_vm
    desktop 600
    out=$(as_root 'systemctl is-active wex-journal-bridge.socket 2>/dev/null; systemctl cat wex-journal-bridge.socket >/dev/null 2>&1 || echo absent' \
        | tr -d '\r' | grep -E '^(active|inactive|failed|absent)$' | tail -n 1)
    # every image this phase runs on has the bridge (it came with it): a missing one fails, never passes (B130's trap)
    [ "$out" != absent ] || fail "this image has no journal bridge (wex-journal-bridge.socket)"
    [ "$out" = active ] || fail "wex-journal-bridge.socket is ${out:-unknown}, not active"
    # session 0's EventLog service connects (it tries every 10 s): the socket starts the bridge, as wexjournal
    for i in $(seq 1 30); do
        out=$(as_root 'echo "bridge=$(systemctl is-active wex-journal-bridge.service) user=$(ps -o user= -C wex-journal-bridge | head -n 1)"' \
            | tr -d '\r' | grep '^bridge=' | tail -n 1)
        [ "$out" = "bridge=active user=wexjournal" ] && break
        sleep 2
    done
    echo "  $out"
    [ "$out" = "bridge=active user=wexjournal" ] || fail "the bridge did not run as wexjournal: $out"
    # a unit that fails to start: Service Control Manager 7000 in session 0's System log, with its description and the
    # failure's text (searched in the store, UTF-16)
    as_root "systemd-run --quiet --unit=wex-test-journal -p Type=oneshot -p 'Description=WexJ Chain Test' /bin/false" >/dev/null 2>&1 || true
    # (grep runs as root through sudo: the store is session 0's account's, mode 0600)
    for i in $(seq 1 30); do
        desc=$(as_root "grep -caP 'W\\x00e\\x00x\\x00J\\x00 \\x00C\\x00h\\x00a\\x00i\\x00n\\x00' $store" | tr -d '\r' | grep -E '^[0-9]+$' | tail -n 1)
        [ "${desc:-0}" -gt 0 ] && break
        sleep 2
    done
    text=$(as_root "grep -caP 'e\\x00x\\x00i\\x00t\\x00e\\x00d\\x00 \\x00w\\x00i\\x00t\\x00h\\x00 \\x00c\\x00o\\x00d\\x00e\\x00 \\x001\\x00' $store" \
        | tr -d '\r' | grep -E '^[0-9]+$' | tail -n 1)
    echo "  System log: description ${desc:-none}, failure text ${text:-none}"
    [ "${desc:-0}" -gt 0 ] || fail "the failed unit is not in session 0's System log"
    [ "${text:-0}" -gt 0 ] || fail "the failure's text is not in the System log's record"
    as_root 'systemctl reset-failed wex-test-journal' >/dev/null 2>&1 || true
    shutdown_vm
}

uwpxaml_state() {   # the uwp-xaml component's state line (installer/tests/uwpxaml-check.py state), as root
    as_root "python3 $PROBES/uwpxaml-check.py state" 120 | tr -d '\r' | grep '^installed=' | tail -n 1
}

phase_uwpxaml() {   # setup's component uwp-xaml: install and uninstall through the backend; see the header
    local out digest n t0
    start_vm
    desktop 600
    out=$(uwpxaml_state)
    echo "  before: $out"
    case "$out" in "installed=no receipt=no dir=no path=no "*) ;; *) fail "uwp-xaml is not absent on the fresh image: ${out:-no answer}" ;; esac
    # where the payload comes from, against the installed backend's pin: a cached zip that is not the pinned one is a
    # failure, never a quiet download (the host's cache must change with the pin)
    out=$(as_root "python3 $PROBES/uwpxaml-check.py source" 120 | tr -d '\r' | grep '^source=' | tail -n 1)
    echo "  payload: $out"
    case "$out" in
        "source=cache "*" match=yes") echo "  payload source: cache (WEX_TEST_XAML_ZIP), digests checked against the pins" ;;
        "source=cache "*) fail "a cached zip does not match the backend's pin (stale WEX_TEST_XAML_ZIP?): $out" ;;
        "source=mixed "*) fail "the cache holds only some of the pinned zips (WEX_TEST_XAML_ZIP lacks an architecture?): $out" ;;
        "source=download "*" stale=-")
            [ -z "$XAML_ZIP" ] || fail "WEX_TEST_XAML_ZIP ($XAML_ZIP) does not name the pinned payloads: $out"
            echo "  payload source: download (no cached zip)" ;;
        "source=download "*) fail "the cache holds a zip that is not the pinned one (stale after a pin change): $out" ;;
        *) fail "no answer about the payload's source: ${out:-none}" ;;
    esac
    # the terms, as Review terms fetches them (a small text from the pinned release)
    out=$(as_root "/usr/local/bin/wex-components --prepare-terms uwp-xaml 2>&1; echo prepare-rc=\$?" 300 | tr -d '\r')
    grep -q '^prepare-rc=0$' <<< "$out" || { grep -v '^prepare-rc=' <<< "$out" | tail -n 5 | sed 's/^/  /'; fail "--prepare-terms failed"; }
    digest=$(as_root "python3 $PROBES/uwpxaml-check.py digest" 120 | tr -d '\r' | sed -n 's/^digest=\([0-9a-f]\{64\}\)$/\1/p' | tail -n 1)
    [ -n "$digest" ] || fail "no accepted digest from the prepared terms"
    # the install, as the front end starts it after Accept (download, check, unpack, registration through session 0)
    t0=$SECONDS
    out=$(as_root "/usr/local/bin/wex-components --install uwp-xaml $digest 2>&1; echo install-rc=\$?" 1200 | tr -d '\r')
    echo "  install: $((SECONDS - t0)) s"
    grep -q '^install-rc=0$' <<< "$out" || { grep -v '^install-rc=' <<< "$out" | tail -n 8 | sed 's/^/  /'; fail "--install uwp-xaml failed"; }
    out=$(uwpxaml_state)
    echo "  installed: $out"
    n=$(sed -n 's/.* classes=\([0-9]*\)\/\1 .*/\1/p' <<< "$out")
    case "$out" in "installed=yes receipt=yes dir=yes path=yes "*) ;; *) fail "the installed component does not verify: ${out:-no answer}" ;; esac
    [ "${n:-0}" -gt 0 ] || fail "not every class of the receipt is registered to windows.ui.xaml.dll: $out"
    out=$(as_root "/usr/local/bin/wex-components --uninstall uwp-xaml 2>&1; echo uninstall-rc=\$?" 600 | tr -d '\r')
    grep -q '^uninstall-rc=0$' <<< "$out" || { grep -v '^uninstall-rc=' <<< "$out" | tail -n 8 | sed 's/^/  /'; fail "--uninstall uwp-xaml failed"; }
    out=$(uwpxaml_state)
    echo "  uninstalled: $out"
    case "$out" in "installed=no receipt=no dir=no path=no classes=0/$n "*) ;; *) fail "the uninstall left something behind: ${out:-no answer}" ;; esac
    shutdown_vm
}

phase_oschoices() {   # work order D3: Return to OS Choices Menu
    open_menu
    select_row "$ROW_OSCHOICES"
    shot highlight
    "${V[@]}" key "$TEST" ret >/dev/null
    # vintner next-boot menu, then a restart: the loader's own menu shows for 30 seconds with no key held. Its
    # recovery entries tell it from the Advanced Options menu, which also says "Advanced Options".
    wait_text "Recovery Console" 180 || fail "no boot loader menu after Return to OS Choices Menu"
    shot loader-menu
    "${V[@]}" key "$TEST" ret >/dev/null   # the generation, highlighted first
    VIA_MENU=   # this start is the generation's own, not the variant's
    desktop 600
    expect_state mode=normal default=graphical.target nm=active timers!=0 cron=active prefetch!=inactive
    expect_check
    expect_session_mode normal
    shutdown_vm
}

phase_normal() {
    local out
    start_vm
    desktop 600
    expect_state mode=normal default=graphical.target nm=active timers!=0 cron=active prefetch!=inactive
    expect_screen '!640x480'   # each start's X server begins at its own mode: Safe Mode's 640x480 is not kept
    out=$(gsh 'echo early=$(ls -A /run/systemd/generator.early 2>/dev/null | grep -c -E "^(default|timers)\.target$")' | grep '^early=')
    [ "$out" = early=0 ] || fail "the boot-mode generator wrote units in a normal start ($out)"
    expect_check
    expect_session_mode normal
    # work order B0: a boot without the menu records its mode where Wine reads it (on images that have the unit)
    out=$(gsh 'echo record=$(cat /run/wineexplorer/bootmode 2>/dev/null || echo none) unit=$(systemctl is-enabled wex-bootmode-record.service 2>/dev/null || echo absent) dir=$(stat -c %U /run/wineexplorer 2>/dev/null)' \
        | grep '^record=' | tail -n 1)
    echo "  $out"
    case "$out" in
        "record=normal unit=enabled dir=root"|"record=none unit=absent dir="*) ;;
        *) fail "the boot mode record: ${out:-no answer}" ;;
    esac
    expect_safeboot 0
    expect_prompt yes
    expect_locale
    expect_theme
    expect_taskbar
    shutdown_vm
}

expect_theme() {   # the default theme (2026-11-12): an account that never chose one has Open Luna after its first
                   # normal logon, which also gives the XP Start menu. An image whose session predates it is reported.
    local out
    out=$(gsh 'echo theme: default=$(grep -c Luna.theme /usr/local/bin/wine-explorer-session-common.sh) current=$(grep -c "^.CurrentTheme.=.*Luna.theme" ~/.wine/user.reg) style=$(grep -c "^.DllName.=.*Luna.msstyles" ~/.wine/user.reg)' \
        | grep '^theme:' | tail -n 1)
    echo "  $out"
    case "$out" in
        *"default=0 "*) echo "  (this image has no default theme)" ;;
        *" current=0 "*|*" style=0") fail "the account does not have the default theme, Open Luna: $out" ;;
        *" current="[1-9]*" style="[1-9]*) shot luna ;;
        *) fail "the theme could not be read: ${out:-no answer}" ;;
    esac
}

expect_locale() {   # the system locale is generated (the locales package and wex-locale-gen): `locale` names no
                    # locale it cannot set. An image without wex-locale-gen is reported, not failed.
    local out
    out=$(gsh 'echo locale: $(grep "^LANG=" /etc/default/locale 2>/dev/null || echo no-LANG) cannot=$(locale 2>&1 >/dev/null | grep -c Cannot) unit=$(systemctl is-enabled wex-locale-gen.service 2>/dev/null || echo absent)' \
        | grep '^locale:' | tail -n 1)
    echo "  $out"
    case "$out" in
        *" cannot=0 "*) ;;
        *unit=absent) echo "  (this image has no wex-locale-gen: the locale is not checked)" ;;
        *) fail "the system locale is not generated (${out:-no answer})" ;;
    esac
}

expect_taskbar() {   # the taskbar is painted and lists Notepad. It stayed black, with no buttons, while
                     # BeginBufferedPaint clipped every buffer away (until Wine 4a1d6d5a25e; taskbar-check.py)
    local out
    gsh "python3 $HELPER --user $USER_NAME notepad.exe >/dev/null; echo started" 30 | grep '^started' >/dev/null \
        || fail "cannot start Notepad"
    wait_window " - Notepad$" 60 Notepad || { shot no-notepad; fail "Notepad did not appear"; }
    sleep 3   # its taskbar button is painted
    "${V[@]}" shot "$TEST" >/dev/null 2>&1
    shot taskbar
    out=$(python3 "$HERE/taskbar-check.py" "$STATE/screen.ppm") || fail "the taskbar is not painted ($out)"
    echo "  $out"
    gsh "pkill -x notepad.exe; echo closed" 30 >/dev/null
}

# The two changes lastgood_change makes: a key in the control set, as a driver's settings added after the saved
# copy, and a Software key, as a program installed meanwhile. (Wine writes no block for a key without values, such as
# System\ControlSet001\Control, so a value cannot be added to one reliably.) A pattern for grep, and the Software key
# as Wine writes it, one per phase: Last Known Good keeps it, so lastgood's would still be there in lastgoodgen.
LKG_CONTROL_KEY='^\[System\\\\ControlSet001\\\\Control\\\\WexLkgTest\]'
lkg_software_key() { printf '%s' "[Software\\\\WexLkgSoftware_$PHASE]"; }

lastgood_change() {   # on the stopped disk, after the saved copy: the two keys above
    local reg=$MNT$MACHINE_REG rc
    attach rw || return 1
    if [ ! -s "$MNT$LASTGOOD_DIR/controlset.reg" ]; then
        echo "no control set was saved"
        detach
        return 1
    fi
    # (the Software key through the environment: awk -v would turn its double backslash into one)
    cp -a "$reg" "$reg.test-tmp" && LKG_SOFTWARE="$(lkg_software_key)" awk '
        { print }
        END {
            print ""
            print "[System\\\\ControlSet001\\\\Control\\\\WexLkgTest] 1794264452"
            print "\"Marker\"=\"changed\""
            print ""
            print ENVIRON["LKG_SOFTWARE"] " 1794264452"
            print "\"Kept\"=\"yes\""
        }
    ' "$reg" > "$reg.test-tmp" && mv -f "$reg.test-tmp" "$reg"
    rc=$?
    echo "  changed on the disk: control=$(grep -c "$LKG_CONTROL_KEY" "$reg") software=$(grep -cF "$(lkg_software_key)" "$reg")"
    detach
    return $rc
}

lastgood_result() {   # on the stopped disk: control=, software=, failed= and saved= counts of the two keys
    local reg=$MNT$MACHINE_REG out
    attach ro || return 1
    out="control=$(grep -c "$LKG_CONTROL_KEY" "$reg")"
    out+=" software=$(grep -cF "$(lkg_software_key)" "$reg")"
    out+=" failed=$(grep -c "$LKG_CONTROL_KEY" "$MNT$LASTGOOD_DIR/failed-controlset.reg" 2>/dev/null)"
    out+=" saved=$(grep -c "$LKG_CONTROL_KEY" "$MNT$LASTGOOD_DIR/controlset.reg" 2>/dev/null)"
    detach
    echo "$out"
}

phase_lastgood() {   # work order D3
    local out
    if [ "$(lkg)" != 1 ]; then
        echo "  no control set saved yet: a normal start first"
        start_vm
        desktop 600
        expect_check
        shutdown_vm
        wait_off 60 || fail "the VM did not power off"
    fi
    lastgood_change || fail "cannot change the machine registry on the disk"
    [ "$(attach ro && grep -c "$LKG_CONTROL_KEY" "$MNT$MACHINE_REG"; detach)" = 1 ] \
        || fail "the test key is not in the machine registry's control set"
    # The generation has started successfully, so Last Known Good puts the control set back and this start goes on
    menu_choice "$ROW_LASTGOOD" "Last Known Good"
    desktop 600
    expect_state mode=normal default=graphical.target nm=active timers!=0 cron=active prefetch!=inactive
    expect_check   # a start through the menu does not count, so it saves nothing either
    expect_session_mode normal
    programs_32_64
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    out=$(lastgood_result) || fail "cannot read the machine registry on the disk"
    echo "  after Last Known Good: $out"
    [ "$out" = "control=0 software=1 failed=1 saved=0" ] \
        || fail "expected the control set back, the Software key kept and the change in the failed copy: $out"
}

phase_lastgoodgen() {   # work order D3 with Vintner Boot: from a generation that has not started successfully,
                        # Last Known Good also restarts into the previous good one (vintner next-boot previous-good)
    local out status
    if [ "$(lkg)" != 1 ]; then
        echo "  no control set saved yet: a normal start first"
        start_vm
        desktop 600
        expect_check
        shutdown_vm
        wait_off 60 || fail "the VM did not power off"
    fi
    # Generation 2: a changed variant changes the publisher's inputs, and a unit publishes at the next start (generation
    # 1's, which counts as usual) and powers off. Generation 2 is then started only through its variant, which counts
    # nothing, so it never starts successfully. The publish waits for vintner-bless and tries again a few times: it
    # mounts boot storage read-write, which fails while something else has it mounted read-only.
    attach rw || fail "cannot mount the overlay"
    cp -a "$MNT/etc/vintner/variants.d/advanced.conf" "$MNT/root/wex-test-advanced.conf"
    sed -i 's/^tokens=.*/& wextest=1/' "$MNT/etc/vintner/variants.d/advanced.conf"
    printf '%s\n' '#!/bin/sh' 'rc=1' 'for try in 1 2 3 4 5; do' \
        '    vintner publish --kernel "$(uname -r)" >> /root/wex-test-publish.log 2>&1 && { rc=0; break; }' \
        '    sleep 5' 'done' 'echo "publish=$rc" >> /root/wex-test-publish.log' 'systemctl --no-block poweroff' \
        > "$MNT/root/wex-test-publish.sh"
    printf '%s\n' '[Unit]' 'Description=Test: publish a generation' 'After=multi-user.target vintner-bless.service' \
        '[Service]' 'Type=oneshot' 'ExecStart=/bin/sh /root/wex-test-publish.sh' '[Install]' 'WantedBy=multi-user.target' \
        > "$MNT/etc/systemd/system/wex-test-publish.service"
    ln -sf /etc/systemd/system/wex-test-publish.service "$MNT/etc/systemd/system/multi-user.target.wants/"
    detach
    start_vm
    wait_off 900 || fail "the start that publishes generation 2 did not power off"
    # Put the disk back as it was, then add a unit that records `vintner status --json` at every start from now on
    attach rw || fail "cannot mount the overlay"
    cp "$MNT/root/wex-test-publish.log" "$OUT/lastgoodgen-publish.log" 2>/dev/null
    out=$(grep '^publish=' "$MNT/root/wex-test-publish.log" 2>/dev/null)
    mv -f "$MNT/root/wex-test-advanced.conf" "$MNT/etc/vintner/variants.d/advanced.conf"
    rm -f "$MNT/etc/systemd/system/multi-user.target.wants/wex-test-publish.service" \
        "$MNT/etc/systemd/system/wex-test-publish.service" "$MNT/root/wex-test-publish.sh" "$MNT/root/wex-test-publish.log"
    if [ "$out" = publish=0 ]; then
        # written whole or not at all, and active once written (the test waits for that before shutting down)
        printf '%s\n' '[Unit]' 'Description=Test: record vintner status' 'After=multi-user.target vintner-bless.service' \
            '[Service]' 'Type=oneshot' 'RemainAfterExit=yes' \
            'ExecStart=/bin/sh -c "vintner status --json > /root/wex-test-status.json.tmp && mv -f /root/wex-test-status.json.tmp /root/wex-test-status.json"' \
            '[Install]' 'WantedBy=multi-user.target' > "$MNT/etc/systemd/system/wex-test-status.service"
        ln -sf /etc/systemd/system/wex-test-status.service "$MNT/etc/systemd/system/multi-user.target.wants/"
    fi
    detach
    [ "$out" = publish=0 ] || fail "vintner publish failed (see $OUT/lastgoodgen-publish.log)"
    lastgood_change || fail "cannot change the machine registry on the disk"
    # The loader highlights generation 2, and its Advanced Options variant is one down. Last Known Good is offered
    # (generation 1), and once chosen the machine restarts into generation 1 with no menu.
    menu_choice "$ROW_LASTGOOD" "Last Known Good"
    VIA_MENU=   # the start that follows is generation 1's own
    desktop 900
    expect_state mode=normal default=graphical.target nm=active timers!=0 cron=active prefetch!=inactive
    expect_check
    # The unit runs after vintner-bless; a shutdown before it ends left an empty file on a loaded host (2026-11-16)
    wait_unit_active wex-test-status.service 180 || echo "  WARNING: the status unit had not finished after 180 seconds"
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    attach rw || fail "cannot mount the overlay"
    cp "$MNT/root/wex-test-status.json" "$OUT/lastgoodgen-status.json" 2>/dev/null
    rm -f "$MNT/etc/systemd/system/multi-user.target.wants/wex-test-status.service" \
        "$MNT/etc/systemd/system/wex-test-status.service" "$MNT/root/wex-test-status.json" \
        "$MNT/root/wex-test-status.json.tmp"
    detach
    [ -s "$OUT/lastgoodgen-status.json" ] \
        || fail "no vintner status was recorded at the start after Last Known Good ($OUT/lastgoodgen-status.json)"
    status=$(python3 -c 'import json, sys
s = json.load(open(sys.argv[1]))
b = s.get("booted") or {}
states = {g["generation"]: g["state"] for g in s.get("generations", [])}
print("booted=%s:%s newest_good=%s gen2=%s" % (b.get("kind"), b.get("generation"), s.get("newest_good"), states.get(2)))' \
        "$OUT/lastgoodgen-status.json" 2>&1)
    echo "  after Last Known Good: $status"
    case "$status" in
        "booted=generation:1 newest_good=1 gen2="*) [ "${status##*gen2=}" != GOOD ] || fail "generation 2 became GOOD: $status" ;;
        *) fail "expected the start after Last Known Good to be generation 1's: $status" ;;
    esac
    out=$(lastgood_result) || fail "cannot read the machine registry on the disk"
    echo "  registry: $out"
    [ "$out" = "control=0 software=1 failed=1 saved=0" ] \
        || fail "expected the control set back, the Software key kept and the change in the failed copy: $out"
}

safecmd_from_failure_screen() {   # on the failure screen: choose Safe Mode with Command Prompt, which restarts into
                                  # the Advanced Options variant; that start goes straight to the mode, with no menu
    local try
    # Up stops the countdown and highlights Last Known Good, or, while nothing can be gone back to, skips it, grayed,
    # to Safe Mode with Command Prompt
    for try in 1 2 3; do
        "${V[@]}" key "$TEST" up >/dev/null
        sleep 1.5
        [ -z "$(countdown)" ] && break
        [ "$try" = 3 ] && fail "Up did not stop the countdown"
    done
    if [ "$(lkg)" = 1 ]; then
        "${V[@]}" key "$TEST" up >/dev/null
        sleep 1
    fi
    shot safecmd-highlighted
    "${V[@]}" key "$TEST" ret >/dev/null
    ! wait_text "Advanced Options Menu" 60 || fail "the variant showed the menu instead of starting the mode chosen"
    VIA_MENU=1   # the variant's start
    logon_screen
    expect_state mode=safecmd default=wex-safemode.target nm=inactive timers=0 cron=inactive prefetch!=active
}

phase_vlasttry() {   # work order D1 on a generation's last try: two starts that never finish (reset before the logon
                     # screen, then on the failure screen), so the third is the generation's last; Safe Mode with
                     # Command Prompt on its failure screen still restarts into this generation's variant (vintner
                     # next-boot variant --generation). The main loop holds the logon screen back, as for vfailed.
                     # The generation is left with no tries: only when named, and last.
    local out
    start_vm
    sleep 15
    wait_serial 150 || fail "the serial console did not answer"
    # a Vintner Boot without --generation takes the flag for a usage error (2); with it, these paths fail later (1)
    out=$(gsh '/usr/sbin/vintner next-boot variant advanced --generation 1 --boot-storage /nonexistent --state-dir /nonexistent >/dev/null 2>&1; echo "generation-flag=$?"' \
        | grep '^generation-flag=' | tail -n 1)
    if [ "$out" = generation-flag=2 ]; then
        echo "  (this image's Vintner Boot has no next-boot variant --generation)"
        shutdown_vm
        return 0
    fi
    "${V[@]}" reset "$TEST" >/dev/null || fail "the Reset button did not work"
    echo "  reset before the logon screen"
    failure_screen
    "${V[@]}" reset "$TEST" >/dev/null || fail "the Reset button did not work"
    echo "  reset on the failure screen"
    # the screendump shows the old screen for a moment after the reset: wait until it is gone
    for _ in $(seq 1 30); do
        "${V[@]}" wait "$TEST" "did not start successfully" --timeout 1 >/dev/null 2>&1 || break
        sleep 1
    done
    failure_screen
    safecmd_from_failure_screen
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    # the start before this one showed the screen with two failed starts before it, and restarted as chosen (read on
    # the stopped disk: the serial console's account cannot read the system journal)
    attach ro || fail "cannot mount the overlay"
    out=$(journalctl --directory="$MNT/var/log/journal" -b -1 -o cat 2>/dev/null \
        | awk '/earlier start\(s\) of this generation failed/ { n = $2 } /cannot restart into/ { r++ }
               END { printf "screen=%s refused=%d\n", n, r }')
    detach
    echo "  last try: $out"
    [ "$out" = "screen=2 refused=0" ] || fail "expected the last try's failure screen (2 earlier failures) to restart: $out"
}

phase_vfailed() {   # "did not start successfully" (wex-failure-check.service, work order D1); the main loop holds
                    # the logon screen back for this phase (delay_logon)
    # Reset once Linux runs, before the logon screen and so before boot-complete.target, where Vintner would count the
    # start good: the loader has counted a try that never finished, as the XP capture was made (a reset during the
    # boot splash). An automatic logon follows Linux within seconds, too soon to reset reliably without the hold.
    start_vm
    sleep 15
    wait_serial 150 || fail "the serial console did not answer"
    "${V[@]}" reset "$TEST" >/dev/null || fail "the Reset button did not work"
    echo "  reset before the logon screen"
    failure_screen
    safecmd_from_failure_screen
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    # The start that showed the screen did not finish either, so the next ordinary start shows it again; left alone,
    # its countdown starts normally, and that start counts
    VIA_MENU=
    start_vm
    failure_screen
    desktop 600
    expect_state mode=normal default=graphical.target nm=active timers!=0 cron=active prefetch!=inactive
    expect_check
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    # ... so the start after it shows no screen (the logon screen is still 90 seconds late)
    start_vm
    ! wait_text "did not start successfully" 80 || fail "the failure screen came back after a start that counted"
    desktop 600
    shutdown_vm
}

shows() { wait_text "$1" 20; }          # a tile is on the screen (wait also tries the white-text threshold)
hides() { ! wait_text "$1" 8; }         # ... and is not

to_logon_screen() {   # from a normal start's desktop to the logon screen (fast user switching)
    if ! gsh 'XDG_SEAT_PATH=/org/freedesktop/DisplayManager/Seat0 dm-tool switch-to-greeter' >/dev/null; then
        "${V[@]}" key "$TEST" meta_l-l >/dev/null   # Windows+L
    fi
    logon_screen
}

# The accounts service by its whole way, as User Accounts and Local Users and Groups go it: a program of the user, session 0's
# service, its server, systemd's socket, wex-accountsd, AccountsService. The suite's helper listens itself and leaves out the check
# that the server is protected, so two faults that closed this way on every installed machine were not seen there (B404).
accounts_chain() {
    local bits out log
    [ -n "$PROBE_DIR" ] && [ -f "$PROBE_DIR/accounts-chain-probe64.exe" ] ||
        { echo "  accounts service: not asked (no accounts-chain-probe in WEX_TEST_PROBES)"; return 0; }
    for bits in 32 64; do
        log=/tmp/wex-accchain$bits.log
        out=$(gsh "rm -f $log; python3 $HELPER --user $USER_NAME --wait --log-file $log $PROBES/accounts-chain-probe$bits.exe list >/dev/null; echo answer: \$(tr -d '\r' < $log | grep -E '^(status|total|open_error|write_error|closed)')" 120 | grep '^answer:' | tail -n 1)
        echo "  accounts service, $bits-bit: $out"
        grep -q '^answer: status=0 ' <<< "$out" && grep -qw "$USER_NAME" <<< "$out" && continue
        gsh "journalctl -b --no-pager -u wex-accountsd.service | tail -n 5" 30
        fail "the accounts service does not answer a $bits-bit program: ${out:-nothing}"
    done
}

phase_accounts() {   # provisioning gave Administrator a test password and hid wexhidden ("Hidden Test")
    local out
    menu_choice "$ROW_SAFE" "Safe Mode"
    logon_screen
    shows Administrator || fail "no Administrator tile on the Safe Mode Welcome screen"
    hides "Hidden Test" || fail "the Safe Mode Welcome screen shows the account hidden by SpecialAccounts\\UserList"
    shows "$USER_NAME" || fail "the Safe Mode Welcome screen does not show $USER_NAME"
    shot tiles-safe
    echo "  Safe Mode Welcome screen: Administrator and $USER_NAME shown, Hidden Test not"
    logon Administrator "$ADMIN_PWFILE"
    safe_desktop 400 administrator   # its session, read as root
    out=$(gsh 'loginctl list-sessions --no-legend | awk "{ print \$3 }" | sort -u | tr "\n" " "' | tail -n 1)
    echo "  sessions: $out"
    grep -qw administrator <<< "$out" || fail "Administrator did not log on"
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    # a normal start logs the test user on automatically; its logon screen leaves out both accounts
    start_vm
    desktop 600
    accounts_chain
    to_logon_screen
    shows "$USER_NAME" || fail "the logon screen of a normal start does not show $USER_NAME"
    hides Administrator || fail "the logon screen of a normal start shows Administrator"
    hides "Hidden Test" || fail "the logon screen of a normal start shows the hidden account"
    shot tiles-normal
    echo "  normal start's logon screen: $USER_NAME shown, Administrator and Hidden Test not"
    shutdown_vm
}

to_classic() {   # Ctrl+Alt+Delete twice on the Welcome screen: the classic "Log On to Windows" dialog (msgina.dll)
    "${V[@]}" key "$TEST" ctrl-alt-delete >/dev/null
    sleep 2
    "${V[@]}" key "$TEST" ctrl-alt-delete >/dev/null
    wait_text "Log On to Windows" 30 || { shot no-classic; fail "Ctrl+Alt+Delete twice did not show the classic logon dialog"; }
}

classic_logon() {   # classic_logon NAME PASSWORD: Alt+U and Alt+P select each box's text, which is typed over
    "${V[@]}" key "$TEST" alt-u >/dev/null
    "${V[@]}" type "$TEST" "$1"
    "${V[@]}" key "$TEST" alt-p delete >/dev/null
    [ -z "$2" ] || "${V[@]}" type "$TEST" "$2"
    "${V[@]}" key "$TEST" ret >/dev/null
}

logon_refused() {   # logon_refused WHAT: XP's "Logon Message", closed with Enter; the dialog stays
    wait_text "could not log you on" 60 || { shot not-refused; fail "no Logon Message for $1"; }
    shot "refused-${1// /-}"
    "${V[@]}" key "$TEST" ret >/dev/null
    wait_text "Log On to Windows" 15 || fail "the classic dialog closed after the Logon Message for $1"
}

classic_sessions() {   # the accounts with a session
    gsh 'loginctl list-sessions --no-legend | awk "{ print \$3 }" | sort -u | tr "\n" " "' | tail -n 1
}

phase_classic() {   # the classic "Log On to Windows" dialog (work order C4): see the header
    local out
    # Safe Mode: the second Ctrl+Alt+Delete shows the dialog on black, "Safe Mode" in the corners
    menu_choice "$ROW_SAFE" "Safe Mode"
    logon_screen
    "${V[@]}" key "$TEST" ctrl-alt-delete >/dev/null
    sleep 3
    wait_text "To begin" 10 || { shot first-press; fail "the first Ctrl+Alt+Delete left the Welcome screen"; }
    wait_text "Log On to Windows" 3 && { shot first-press; fail "the first Ctrl+Alt+Delete showed the classic dialog"; }
    "${V[@]}" key "$TEST" ctrl-alt-delete >/dev/null
    wait_text "Log On to Windows" 30 || { shot no-classic; fail "the second Ctrl+Alt+Delete did not show the classic dialog"; }
    wait_text "Safe Mode" 10 || { shot classic-safe; fail "no \"Safe Mode\" in the corners behind the classic dialog"; }
    shot classic-safe
    echo "  Safe Mode: the first Ctrl+Alt+Delete changes nothing, the second shows the dialog with Safe Mode around it"
    classic_logon Administrator "$(cat "$ADMIN_PWFILE")"
    safe_desktop 400 administrator
    out=$(classic_sessions)
    echo "  sessions: $out"
    grep -qw administrator <<< "$out" || fail "Administrator did not log on through the classic dialog"
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    # a normal start logs the test account on; its logon screen (fast user switching) then
    start_vm
    desktop 600
    to_logon_screen
    to_classic
    shot classic
    # wait_text also reads with a threshold: the plain pass loses the small labels on 1280 x 800
    wait_text "User name" 10 || fail "the classic dialog has no User name box"
    # the name comes in after the dialog shows (b1124a on UEFI: still empty at 10 seconds; the window probe now
    # finds the desktop sooner than OCR of "Recycle Bin" did, so the logon screen comes up on a busier machine)
    wait_text "Administrator" 30 || fail "the classic dialog does not fill in the last user, Administrator"
    echo "  normal start: the dialog fills in Administrator"
    # Luna's blue caption, as XP's themed logon desktop has (wex-greeter.sh), not Wine's white Light one: the dialog
    # (417 x 241) is centred across, its top where a 411-pixel template would be centred (msgina's logon.c)
    local size w h rgb r g b
    "${V[@]}" shot "$TEST" >/dev/null 2>&1 || fail "no screenshot"
    size=$(head -n 2 "$STATE/screen.ppm" | tail -n 1)
    w=${size% *} h=${size#* }
    case "$w$h" in ''|*[!0-9]*) fail "cannot read the screen's size: $size" ;; esac
    rgb=$(python3 "$HERE/screen-pixel.py" "$STATE/screen.ppm" $(((w - 417) / 2 + 300)) $(((h - 411) / 2 + 14))) \
        || fail "cannot read the screenshot"
    read -r r g b <<< "$rgb"
    echo "  caption: $rgb"
    [ "$b" -ge 150 ] && [ "$r" -le 120 ] || { shot unthemed; fail "the classic dialog's caption is not Luna's blue: $rgb"; }
    "${V[@]}" key "$TEST" alt-o >/dev/null
    wait_text "Shut Down" 10 || { shot no-options; fail "Options did not show Shut Down..."; }
    shot options
    "${V[@]}" key "$TEST" esc >/dev/null
    wait_text "To begin" 30 || { shot no-cancel; fail "Cancel did not go back to the Welcome screen"; }
    echo "  Options shows Shut Down...; Cancel goes back to the Welcome screen"
    to_classic
    classic_logon Administrator not-the-password
    logon_refused "a wrong password"
    classic_logon root ""
    logon_refused "root"
    classic_logon WexHidden x
    logon_refused "a password for an account without one"
    echo "  Logon Message: a wrong password, root, a password typed for an account without one"
    classic_logon WexHidden ""
    desktop 600 wexhidden
    out=$(classic_sessions)
    echo "  sessions: $out"
    grep -qw wexhidden <<< "$out" || fail "the hidden account did not log on as WexHidden"
    echo "  the hidden account logged on, its name typed as WexHidden"
    shutdown_vm
}

active_user() {   # the account of the seat's active session
    gsh 'loginctl show-session "$(loginctl show-seat seat0 -p ActiveSession --value)" -p Name --value' | tr -d '\r' \
        | grep -E '^[a-z_][a-z0-9_-]*$' | sed -n 1p
}

blank_lock_check() {   # blank_lock_check x11|wayland: the blank account (wexhidden) logs on at the greeter, Win+L locks, and the
                       # unlock is the greeter's: the blank password unlocks, an empty password for an account that has one
                       # does not (docs/BLANK_PASSWORDS.md, G5: the lock is LightDM's Seat.Lock, so the lock screen is the
                       # greeter and the PAM service is the same `lightdm`)
    local out before after
    desktop 600
    to_logon_screen
    to_classic
    classic_logon WexHidden ""
    desktop 600 wexhidden
    [ "$(active_user)" = wexhidden ] || fail "wexhidden's session is not the active one after a blank logon"
    before=$(gsh 'loginctl list-sessions --no-legend | awk "\$3 == \"wexhidden\" { print \$1 }"' | tr -d '\r' | grep -E '^[0-9]+$' | sed -n 1p)
    [ -n "$before" ] || fail "no session of wexhidden"
    if [ "$1" = wayland ]; then
        gsh 'pgrep -c -u wexhidden -x wexcomp' | grep '^[1-9]' >/dev/null || fail "wexhidden's session does not run under wexcomp"
    fi
    echo "  $1: wexhidden logged on with a blank password (session $before)"
    sleep 3
    "${V[@]}" key "$TEST" meta_l-l >/dev/null
    logon_screen
    shot locked
    to_classic
    classic_logon "$USER_NAME" ""
    logon_refused "an empty password for $USER_NAME, who has one"
    classic_logon WexHidden ""
    desktop 120 wexhidden
    sleep 3
    [ "$(active_user)" = wexhidden ] || { shot not-unlocked; fail "the blank password did not unlock wexhidden's session"; }
    after=$(gsh 'loginctl list-sessions --no-legend | awk "\$3 == \"wexhidden\" { print \$1 }"' | tr -d '\r' | grep -E '^[0-9]+$' | sed -n 1p)
    [ "$after" = "$before" ] || fail "unlocking made a new session of wexhidden ($before, then $after)"
    shot unlocked
    echo "  $1: Win+L locked; an empty password for $USER_NAME was refused; the blank password unlocked session $after"
}

phase_blanklock() {   # the lock screen and blank passwords, in the X11 and the Wayland session. Only when named
    start_vm
    blank_lock_check x11
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    USER_NAME=wexhidden saved_session wine-explorer-wayland || fail "cannot save the Wayland session for wexhidden"
    start_vm
    blank_lock_check wayland
    shutdown_vm
    wait_off 60 || fail "the VM did not power off"
    USER_NAME=wexhidden saved_session restore || fail "cannot put the saved session back"
}

run_command() {   # run_command TEXT WINDOW SHOT [OCR_TEXT]: Win+R, TEXT and Enter, then a window titled WINDOW (a
                  # regular expression; OCR of OCR_TEXT, default WINDOW, on an image without the window probe)
    "${V[@]}" key "$TEST" meta_l-r >/dev/null
    wait_window '^Run$' 20 "Type the name" || { shot "no-run-$3"; fail "Win+R did not open Run (before $1)"; }
    "${V[@]}" type "$TEST" "$1"
    "${V[@]}" key "$TEST" ret >/dev/null
    wait_window "$2" 60 "${4:-$2}" || { shot "no-$3"; fail "Run did not run $1"; }
    shot "$3"
    echo "  Run: $1"
}

close_window() {   # close_window KEY REGEX: KEY (esc, alt-f4) closes the window titled REGEX; a bounded wait for it to
                   # go (review 2026-11-23 #7: fixed sleeps after closing windows), pressed once more if it stays.
                   # Also after a failed subresult, so the next one starts from the desktop.
    local rc
    window_gone "$2" 0
    [ $? = 0 ] && return 0   # not open (closed already, or never opened)
    "${V[@]}" key "$TEST" "$1" >/dev/null
    window_gone "$2" 10
    rc=$?
    [ "$rc" = 1 ] || return 0   # gone, or an image without the probe (2 seconds waited, as before)
    "${V[@]}" key "$TEST" "$1" >/dev/null
    window_gone "$2" 10 || echo "  WARNING: the window '$2' is still open"
}

RUNDIALOG_WORDPAD='C:\Program Files\Windows NT\Accessories\wordpad.exe'
run_sysdm_advanced() {   # a program and its parameters, which Wine's Run took as one file name; the tab by OCR
    run_command 'control sysdm.cpl,,3' '^System Properties$' sysdm-advanced "Environment Variables"
    wait_text "Environment Variables" 30 || fail "control sysdm.cpl,,3 did not open System Properties on Advanced"
}
run_cpl() {   # a Control Panel file: cplfile has one verb, cplopen, and no default
    run_command 'sysdm.cpl' '^System Properties$' sysdm "Computer Name"
}
run_notepad() { run_command 'notepad %USERPROFILE%\runtest.txt' '^runtest[.]txt - Notepad$' notepad "runtest.txt - Notepad"; }
# WordPad's title is Wine's ("runtest.txt - Wine Wordpad"), so the file's name is what counts; each has its own
run_wordpad_quoted() { run_command "\"$RUNDIALOG_WORDPAD\" %USERPROFILE%\\runtest.txt" '^runtest[.]txt - ' wordpad-quoted "runtest.txt -"; }
run_wordpad_spaces() { run_command "$RUNDIALOG_WORDPAD %USERPROFILE%\\runtest2.txt" '^runtest2[.]txt - ' wordpad-spaces "runtest2.txt -"; }
run_wordpad_alias() { run_command wordpad 'Wine Wordpad' wordpad-alias "Wine Wordpad"; }
run_write_alias() { run_command write 'Wine Wordpad' write-alias "Wine Wordpad"; }
# the whole line is still one name first: a document whose path has spaces opens
run_spaces() { run_command '%USERPROFILE%\Run Test\read me.txt' '^read me[.]txt - ' spaces "read me.txt -"; }
run_folder() {   # a folder whose name has spaces, with no "DDE failure.": the folder class's DDE conversation is not
                 # taken by shell32's DDE server, so ShellExecute starts its command (explorer.exe "%1"), which opens
                 # the folder; that counts as done (Wine 1d6c6a65acf; before, it reported the failure once it was open)
    run_command 'C:\Program Files\Common Files' 'Common Files' folder
    ! wait_text "DDE failure" 10 || { shot folder-dde; fail "opening a folder reported a DDE failure"; }
    window_gone '^Run$' 5
    case $? in
        1) shot folder-run; fail "Run stayed open after opening a folder" ;;
        2) ! wait_text "Type the name" 3 || { shot folder-run; fail "Run stayed open after opening a folder"; } ;;
    esac
}
run_missing() {   # nothing by that name: the error (its text by OCR), and Run stays open with the line
    "${V[@]}" key "$TEST" meta_l-r >/dev/null
    wait_window '^Run$' 20 "Type the name" || fail "Win+R did not open Run (before the missing program)"
    "${V[@]}" type "$TEST" "wexnosuchprogram /x"
    "${V[@]}" key "$TEST" ret >/dev/null
    wait_text "cannot find" 30 || { shot no-error; fail "Run did not report a program that does not exist"; }
    shot error
    "${V[@]}" key "$TEST" ret >/dev/null
    wait_window '^Run$' 15 "Type the name" || { shot run-closed; fail "Run closed after the error"; }
    echo "  Run: a missing program gets the error, and Run stays open"
}

phase_rundialog() {   # Run (Win+R) runs what XP's runs: see the header. Each variant is a subresult; after each, its
                      # window is closed and waited for, so a failed one leaves the next a clean desktop.
    start_vm
    desktop 600
    gsh 'cd "$HOME/.wine/drive_c/users/$USER" && printf "Run test\r\n" > runtest.txt && printf "Run test 2\r\n" > runtest2.txt && mkdir -p "Run Test" && printf "Run test 3\r\n" > "Run Test/read me.txt" && echo made' \
        | grep '^made' >/dev/null || fail "cannot make the test files"
    subresult parameters run_sysdm_advanced;  close_window esc '^System Properties$'
    subresult cpl run_cpl;                    close_window esc '^System Properties$'
    subresult environment run_notepad;        close_window alt-f4 '^runtest[.]txt - Notepad$'
    subresult wordpad-quoted run_wordpad_quoted; close_window alt-f4 '^runtest[.]txt - '
    subresult wordpad-spaces run_wordpad_spaces; close_window alt-f4 '^runtest2[.]txt - '
    subresult wordpad-alias run_wordpad_alias; close_window alt-f4 'Wine Wordpad'
    subresult write-alias run_write_alias; close_window alt-f4 'Wine Wordpad'
    subresult spaces run_spaces;              close_window alt-f4 '^read me[.]txt - '
    subresult folder run_folder;              close_window alt-f4 'Common Files'
    close_window esc '^Run$'   # left open by a failed variant
    subresult missing run_missing;            close_window esc '^Run$'
    gsh 'cd "$HOME/.wine/drive_c/users/$USER" && rm -rf runtest.txt runtest2.txt "Run Test"' >/dev/null
    shutdown_vm
    subresults_end
}

popup_windows() { session_probe "$USER_NAME" 60 "--windows"; }   # the window probe's list of the test account's X windows
popup_one() {   # popup_one NAME ACTION CLOSE_KEY [strict]: ACTION (a function) opens a popup; the new window is checked;
                # CLOSE_KEY closes it. strict: with composition on, a missing shadow fails (otherwise a note)
    local name=$1 action=$2 key=$3 strict=${4:-}
    popup_windows > "$OUT/popups-$name-before.txt"
    [ -s "$OUT/popups-$name-before.txt" ] || fail "the window probe gave no list (an image without xwininfo, or a Wayland session)"
    "$action" || fail "$name: the action failed"
    sleep 2   # the popup is drawn, and a shadow is composed
    popup_windows > "$OUT/popups-$name-after.txt"
    "${V[@]}" shot "$TEST" >/dev/null 2>&1 || fail "$name: no screenshot"
    shot "$name"
    python3 "$HERE/popup-check.py" "$OUT/popups-$name-before.txt" "$OUT/popups-$name-after.txt" "$STATE/screen.ppm" \
        "$POPUP_COMPOSITION" ${strict:+strict} | tee "$OUT/popups-$name.txt"
    local rc=${PIPESTATUS[0]}
    "${V[@]}" key "$TEST" "$key" >/dev/null   # closes it, also after a failed check: the next starts from the desktop
    sleep 1
    return "$rc"
}
popup_start_menu() { "${V[@]}" key "$TEST" meta_l >/dev/null; }
popup_context_menu() { "${V[@]}" click "$TEST" 640 300 right >/dev/null; }
popup_tooltip() {   # the pointer rests on the notification area's clock (the bottom right corner of the taskbar)
    local size w h
    size=$(grep -o 'size=[0-9]*x[0-9]*' "$OUT/popups-tooltip-before.txt" | sed 's/size=//' | awk -Fx '{ print $1 * $2, $0 }' | sort -n | tail -1 | cut -d' ' -f2)
    w=${size%x*}; h=${size#*x}
    [ -n "$w" ] && [ -n "$h" ] || return 1
    "${V[@]}" move "$TEST" $((w - 90)) $((h - 40)) >/dev/null   # off it first: a tooltip needs the pointer to arrive
    sleep 1
    "${V[@]}" move "$TEST" $((w - 40)) $((h - 14)) >/dev/null
    sleep 2           # past the tooltip's delay
}


shell_kill() {   # the test account's explorer is killed; the new one's desktop and taskbar must come up (B120)
    local old new i gap
    old=$(gsh 'pgrep -u "$USER" -f "explorer.exe /desktop" | tail -1' | tr -d '\r' | grep -E '^[0-9]+$' | sed -n 1p)
    [ -n "$old" ] || fail "no explorer of $USER_NAME to kill"
    # In the guest, to the tenth of a second: how long after the new desktop window the new taskbar is there. The windows of the killed
    # shell stay until then, so "the desktop is ready" alone is no answer. Batch 1275 first took 3 s here, at each logon too: a thread of
    # the shell loaded winspool.drv, which looked for printers on the network under the loader's lock.
    gap=$(session_probe "$USER_NAME" 100 "--restart-gap --timeout 60" | tr -d '\r' | grep -oE '^gap=([0-9]+|none)' | sed -n 1p)
    echo "  the taskbar after the new desktop: ${gap#gap=} ms"
    case $gap in gap=none|'') fail "no new desktop and taskbar after kill -9" ;; esac
    [ "${gap#gap=}" -le 2000 ] || fail "the taskbar came ${gap#gap=} ms after the desktop (at most 2000)"
    desktop 120 || fail "the shell did not come back after kill -9 (the supervisor's restart)"
    for i in 1 2 3 4 5 6; do
        new=$(gsh 'pgrep -u "$USER" -f "C:.windows.system32.explorer.exe /desktop" | tail -1' | tr -d '\r' | grep -E '^[0-9]+$' | sed -n 1p)
        [ -n "$new" ] && break
        sleep 2
    done
    [ -n "$new" ] || fail "no explorer after the restart"
    [ "$new" != "$old" ] || fail "the explorer after the restart is the old one ($old)"
    echo "  explorer $old killed, now $new"
    shot shell-restarted
}

phase_shellrestart() {   # see the header
    start_vm
    desktop 600
    POPUP_COMPOSITION=$(gsh 'grep -c "^\"Composition\"=dword:00000001" "$HOME/.wine/user.reg" 2>/dev/null; true' | tr -d '\r' | grep -E '^[0-9]+$' | sed -n 1p)
    [ "${POPUP_COMPOSITION:-0}" -ge 1 ] 2>/dev/null && POPUP_COMPOSITION=1 || POPUP_COMPOSITION=0
    echo "  guest desktop composition: $POPUP_COMPOSITION"
    subresult restart shell_kill
    subresult popup-after popup_one context-menu-after-restart popup_context_menu esc
    shutdown_vm
    subresults_end
}

# The Run dialog's drop-down list. Its list window (ComboLBox, a popup of class explorer.exe, no name) is created with the
# combo and is hidden (viewable=0) until it drops, so "new" for popup-check.py means hidden before and viewable after.
# Batch 1139: F4 sent to the dialog opened nothing on any image (the list stayed hidden, 278x132). Now the dialog is
# clicked into its edit first (a click is what a user does, and it puts the keyboard focus there), the command's console
# is waited out, and each way of dropping the list is tried in turn and logged: F4, Alt+Down, the arrow button.
popup_viewable() {   # popup_viewable FILE: how many viewable windows of the probe's list
    grep -c 'viewable=1' "$1"
}
popup_combo_try() {   # popup_combo_try LABEL: the list after a way of dropping it; 0 when a window became viewable
    local label=$1
    sleep 1
    popup_windows > "$OUT/popups-combo-$label.txt"
    echo "  combo: after $label: $(popup_viewable "$OUT/popups-combo-$label.txt") viewable windows (before: $COMBO_BEFORE_COUNT)"
    grep -E 'size=[0-9]+x[0-9]+ at=[-0-9]+,[-0-9]+ class=explorer[^ ]* name=$' "$OUT/popups-combo-$label.txt" | sed 's/^/    unnamed: /'
    [ "$(popup_viewable "$OUT/popups-combo-$label.txt")" -gt "$COMBO_BEFORE_COUNT" ]
}
popup_combo_open() {   # the dialog is open with a history entry; drop the list by F4, then Alt+Down, then the arrow
    local line x y
    popup_windows > "$OUT/popups-combo-start.txt"
    COMBO_BEFORE_COUNT=$(popup_viewable "$OUT/popups-combo-start.txt")
    line=$(grep -m1 -E 'viewable=1 .* name=Run$' "$OUT/popups-combo-start.txt")
    x=$(echo "$line" | sed -n 's/.* at=\(-\{0,1\}[0-9]*\),\(-\{0,1\}[0-9]*\) .*/\1/p')
    y=$(echo "$line" | sed -n 's/.* at=\(-\{0,1\}[0-9]*\),\(-\{0,1\}[0-9]*\) .*/\2/p')
    [ -n "$x" ] && [ -n "$y" ] || { echo "  combo: the Run dialog is not in the window list"; return 1; }
    echo "  combo: Run at $x,$y; the combo's list before: $(grep -E 'size=[0-9]+x[0-9]+ at=[-0-9]+,[-0-9]+ class=explorer[^ ]* name=$' "$OUT/popups-combo-start.txt" | tr '\n' ';')"
    "${V[@]}" click "$TEST" $((x + 150)) $((y + 99)) >/dev/null   # into the edit: the keyboard focus is in the combo
    sleep 1
    shot combo-before-key
    "${V[@]}" key "$TEST" f4 >/dev/null
    popup_combo_try f4 && return 0
    "${V[@]}" key "$TEST" alt-down >/dev/null
    popup_combo_try altdown && return 0
    "${V[@]}" click "$TEST" $((x + 338)) $((y + 99)) >/dev/null   # the arrow button at the combo's right end
    popup_combo_try arrow && return 0
    echo "  combo: no way of dropping the list worked (the lists are in $OUT/popups-combo-*.txt)"
    return 0   # popup-check.py reports "no new viewable window" with the same lists: one failure, with the evidence above
}
popup_combo() {   # the Run dialog is opened (Win+R), one command is run so the history has an entry, and it is opened again
    "${V[@]}" key "$TEST" meta_l-r >/dev/null
    wait_window '^Run$' 20 "Type the name" || fail "combo: Win+R did not open Run"
    "${V[@]}" type "$TEST" 'cmd /c exit'
    "${V[@]}" key "$TEST" ret >/dev/null
    window_gone '^Run$' 20
    sleep 3   # the command's console (conhost) has gone and Explorer has the foreground back
    "${V[@]}" key "$TEST" meta_l-r >/dev/null
    wait_window '^Run$' 20 "Type the name" || fail "combo: Win+R did not open Run the second time"
    sleep 1
    popup_one combo-dropdown popup_combo_open esc
    local rc=$?
    close_window esc '^Run$'
    return $rc
}

phase_popups() {   # see the header: the shell's popups have no black box, and a shadow with composition on
    start_vm
    desktop 600
    # the guest's own setting (its user.reg), not the host's: 1 on an image packaged with WEX_DWM_COMPOSITION=1
    POPUP_COMPOSITION=$(gsh 'grep -c "^\"Composition\"=dword:00000001" "$HOME/.wine/user.reg" 2>/dev/null; true' | tr -d '\r' | grep -E '^[0-9]+$' | sed -n 1p)
    [ "${POPUP_COMPOSITION:-0}" -ge 1 ] 2>/dev/null && POPUP_COMPOSITION=1 || POPUP_COMPOSITION=0
    echo "  guest desktop composition: $POPUP_COMPOSITION"
    # the Start menu and the context menu must have their shadow with composition on (b1140b uefi: bottom and right);
    # the tooltip stays a note: it sits over the taskbar's edge, where the 2 px sample is another surface than the reference
    subresult start-menu popup_one start-menu popup_start_menu esc strict
    subresult context-menu popup_one context-menu popup_context_menu esc strict
    subresult tooltip popup_one tooltip popup_tooltip esc
    subresult combo-dropdown popup_combo
    shutdown_vm
    subresults_end
}

# ---- the overlay ----

command -v qemu-nbd >/dev/null || die "qemu-nbd is missing"
[ -f "$SRC_DISK" ] || die "no disk $SRC_DISK"
running "$SRC_DISK" && die "$SOURCE is running; stop it first"
if [ -e "$STATE/disk.qcow2" ]; then
    # an overlay of SOURCE_VM, or (a stage run before baselines) of the installed disk the baseline was made from
    backing=$(qemu-img info "$STATE/disk.qcow2" 2>/dev/null | sed -n 's/^backing file: //p')
    [ -n "$backing" ] && { [ "$backing" = "$SRC_DISK" ] \
        || [ "$backing" = "$(cat "$VMTEST_DIR/$SOURCE/baseline.source" 2>/dev/null)" ]; } \
        || die "$STATE/disk.qcow2 exists and is not an overlay of $SOURCE; choose another TEST_VM"
    "${V[@]}" stop "$TEST" >/dev/null 2>&1 || true
    wait_off 30 || die "$TEST is still running"
fi
inputs_stamp() {   # inputs_stamp INSTALLED_DISK: what the provisioning depends on, as one checksum
    {
        echo "firmware=$FIRMWARE files=$FILES user=$USER_NAME password=${WEX_TEST_PASSWORD_FILE:-}"
        if [ -n "$WINE_TAR" ]; then sha256sum < "$WINE_TAR"; fi
        if [ -n "$PROBE_DIR" ]; then (cd "$PROBE_DIR" && sha256sum -- *.exe 2>/dev/null); fi
        sha256sum < "$HERE/session-run.py"
        sha256sum < "$REPO/scripts/gfx-perf-sample.sh" 2>/dev/null
        [ "$FILES" = branch ] && for entry in "${SAFE_MODE_FILES[@]}"; do
            read -r _ src _ <<< "$entry"; sha256sum < "$REPO/$src"
        done
        sed -n '/^# ---- the overlay ----$/,/^# ---- the phases ----$/p' "$HERE/safe-mode.sh" | sha256sum
        stat -L -c '%s %Y %i' "$1"
    } | sha256sum | cut -c1-64
}

if [ "$BASELINE" = use ]; then
    [ -f "$VMTEST_DIR/$SOURCE/baseline.stamp" ] && [ "$(stat -c %a "$SRC_DISK")" = 444 ] \
        || die "$SOURCE is not a provisioned baseline (WEX_SAFEMODE_BASELINE=make)"
    [ "$(inputs_stamp "$(cat "$VMTEST_DIR/$SOURCE/baseline.source")")" = "$(cat "$VMTEST_DIR/$SOURCE/baseline.stamp")" ] \
        || die "the baseline $SOURCE was provisioned from other inputs; make it again"
fi
rm -rf -- "$STATE"
mkdir -p "$OUT"
qemu-img create -q -f qcow2 -b "$SRC_DISK" -F qcow2 "$STATE/disk.qcow2" || die "cannot create the overlay"
if [ -n "${WEX_TEST_PASSWORD_FILE:-}" ]; then
    PWFILE=$WEX_TEST_PASSWORD_FILE
else
    # a generated password (blank passwords log on at the greeter only, docs/BLANK_PASSWORDS.md: the serial login and
    # sudo -S need a real one); the baseline's provisioning set it, a fresh provisioning generates it
    PWFILE=$OUT/password
    if [ "$BASELINE" = use ] && [ -s "$VMTEST_DIR/$SOURCE/safe-mode/password" ]; then
        cp "$VMTEST_DIR/$SOURCE/safe-mode/password" "$PWFILE" || die "cannot copy the baseline's password"
    else
        head -c 64 /dev/urandom | base64 | tr -dc 'A-Za-z0-9' | head -c 16 > "$PWFILE"   # pipefail: 88 bytes, written at once
        WEX_SET_USER_PASSWORD=1
    fi
fi
ADMIN_PWFILE=$OUT/admin-password

if [ "$BASELINE" = use ]; then
    # the baseline's provisioning is this overlay's: its variable store (UEFI) as the provisioning boot left it, the
    # Administrator's password it set, and its log
    echo "=== $TEST: overlay of the provisioned baseline $SOURCE, $FIRMWARE, Safe Mode files: $FILES"
    [ ! -f "$VMTEST_DIR/$SOURCE/efivars.fd" ] || cp "$VMTEST_DIR/$SOURCE/efivars.fd" "$STATE/efivars.fd" \
        || die "cannot copy the baseline's variable store"
    cp "$VMTEST_DIR/$SOURCE/safe-mode/admin-password" "$ADMIN_PWFILE" || die "the baseline has no Administrator password"
    cp "$VMTEST_DIR/$SOURCE/safe-mode/provision.log" "$OUT/provision.log" 2>/dev/null
else   # the provisioning, to "---- the phases ----" (not indented)
echo "=== $TEST: overlay of $SOURCE, $FIRMWARE, Safe Mode files: $FILES"

attach rw || die "cannot mount the overlay"
install -D -m 755 "$HERE/session-run.py" "$MNT$HELPER" || die "cannot install the test helper"
# every SysRq function, so that fail() can log blocked tasks (Debian's default, 438, allows sync but no task dumps)
printf '%s\n' '# installer/tests/safe-mode.sh' 'kernel.sysrq = 1' > "$MNT/etc/sysctl.d/90-wex-test-sysrq.conf" \
    || die "cannot allow SysRq"
# B161: the serial getty of this test image never takes part in systemd's terminal reset: Type=simple, TTYReset=no,
# TTYVHangup=no. Any boot can lose a race between the two getty children, getty@tty1 and serial-getty@ttyS0, which
# serialise on a BSD flock (systemd's terminal reset): the winner keeps the lock for as long as its agetty runs, because
# both children have fd 3 open on /dev/console and it survives the exec (systemd 257.13; /proc/locks showed the lock
# held by getty@tty1's agetty, sitting at its login read, with the serial getty's child still named "(agetty)",
# blocked in flock, NRestarts=0). The serial console then gave no login prompt for 150 s and more: "the serial console
# did not answer" (vfailed: its LightDM hold decides when the Type=idle waits of both gettys end, so the serial getty
# lost in 5 of 18 starts, none of 15 without the hold) and "no answer" / "no boot ID" after a restart (startrec, on a
# loaded host). Type=simple alone, so that the serial getty does not wait for the job queue and takes the lock first,
# gave 18 of 18 vfailed starts; with TTYReset=no and TTYVHangup=no as well (agetty runs with --noreset anyway) the
# serial getty should not need the reset's lock whoever starts first (not checked directly): 18 of 18 again, and the
# console answered in 0 to 1 s. The getty is the test's own (the serial login of a vmtest.py machine, see
# textsetup/screens.c), so the images under test are not changed.
mkdir -p "$MNT/etc/systemd/system/serial-getty@.service.d" &&
    printf '%s\n' '# installer/tests/safe-mode.sh (B161)' '[Service]' 'Type=simple' 'TTYReset=no' 'TTYVHangup=no' \
        > "$MNT/etc/systemd/system/serial-getty@.service.d/wex-test-simple.conf" \
    || die "cannot set the serial getty's type"

diag_install || die "cannot install the stuck-state dump and the debug logging"
if [ -n "$PROBE_DIR" ]; then
    install -m 755 "$PROBE_DIR/safeboot-probe32.exe" "$PROBE_DIR/safeboot-probe64.exe" "$MNT$PROBES/" \
        || die "cannot install the Safe Mode probes"
    if [ -f "$PROBE_DIR/tierprobe64.exe" ]; then   # expect_prompt
        install -m 755 "$PROBE_DIR/tierprobe64.exe" "$MNT$PROBES/" || die "cannot install the elevation probe"
    fi
    for bits in 32 64; do   # the display probe (waylanddisplay), when the directory has it
        if [ -f "$PROBE_DIR/accounts-chain-probe$bits.exe" ]; then   # the accounts phase's client of the accounts service
            install -m 755 "$PROBE_DIR/accounts-chain-probe$bits.exe" "$MNT$PROBES/" || die "cannot install the accounts probe"
        fi
        if [ -f "$PROBE_DIR/display-probe$bits.exe" ]; then
            install -m 755 "$PROBE_DIR/display-probe$bits.exe" "$MNT$PROBES/" || die "cannot install the display probe"
        fi
        if [ -f "$PROBE_DIR/gfx-perf-probe$bits.exe" ]; then   # the perf phase's frame-time probe
            install -m 755 "$PROBE_DIR/gfx-perf-probe$bits.exe" "$MNT$PROBES/" || die "cannot install the perf probe"
        fi
    done
    install -m 755 "$REPO/scripts/gfx-perf-sample.sh" "$MNT$PROBES/" || die "cannot install the perf sampler"
fi
STEP=
if [ "$FILES" = branch ]; then
    for entry in "${SAFE_MODE_FILES[@]}"; do
        read -r mode src dst <<< "$entry"
        install -D -m "$mode" "$REPO/$src" "$MNT/$dst" || die "cannot install $src"
    done
    {
        echo '#!/bin/sh'
        echo 'set -e'
        awk '/^# Safe Mode \(docs\/SAFE_MODE\.md\)/ { p = 1 } /^systemctl daemon-reload/ { p = 0 } p' \
            "$REPO/installer/package-wine.sh"
    } > "$MNT/root/wex-test-safemode-postinst.sh"
    grep -q pam_exec "$MNT/root/wex-test-safemode-postinst.sh" \
        || die "the Safe Mode part of the postinst was not found in installer/package-wine.sh"
    STEP='sh -x /root/wex-test-safemode-postinst.sh; echo "postinst=$?"'
    if [ -n "$WINE_TAR" ]; then
        cp -- "$WINE_TAR" "$MNT/root/wex-test-wine.tar.gz" || die "cannot copy the Wine tarball onto the overlay"
        # then what the Wine package's postinst does: update the machine root, whose HKLM gets wine.inf's changes
        # (the SafeBoot lists); a user's prefix update cannot write the machine's HKLM under the system role
        STEP='tar -xzf /root/wex-test-wine.tar.gz -C / --no-same-owner; echo "wine=$?"; rm -f /root/wex-test-wine.tar.gz
if [ -d /var/lib/wineexplorer/machine/drive_c/windows/system32 ] && [ -x /usr/local/bin/wex-setup-machine.sh ]; then
    /usr/local/bin/wex-setup-machine.sh --update; echo "machine=$?"
fi
'"$STEP"
    fi
fi
# a random password for the Administrator account (work order C4), for this overlay only
head -c 64 /dev/urandom | base64 | tr -dc 'A-Za-z0-9' | head -c 16 > "$ADMIN_PWFILE"   # pipefail: 88 bytes, written at once
install -m 600 "$ADMIN_PWFILE" "$MNT/root/wex-test-admin-password" || die "cannot copy the Administrator password"
if [ -n "${WEX_SET_USER_PASSWORD:-}" ]; then
    install -m 600 "$PWFILE" "$MNT/root/wex-test-user-password" || die "cannot copy the test user's password"
fi
{
    echo '#!/bin/sh'
    echo '# installer/tests/safe-mode.sh: runs once, removes itself and powers off'
    echo 'exec > /root/wex-test-provision.log 2>&1'
    echo "$STEP"
    cat <<'EOF'
# test accounts (work order C4, C7): Administrator with the test password; wexhidden hidden by SpecialAccounts\UserList
if getent passwd administrator >/dev/null; then
    printf 'administrator:%s\n' "$(cat /root/wex-test-admin-password)" | chpasswd; echo "adminpw=$?"
fi
rm -f /root/wex-test-admin-password
# the test user gets a real password: without nullok (blank passwords log on at the greeter only) the serial login and
# sudo -S cannot use an empty one. wexhidden stays blank, for the greeter-only checks.
if [ -f /root/wex-test-user-password ]; then
    printf '%s:%s\n' "__WEX_TEST_USER__" "$(cat /root/wex-test-user-password)" | chpasswd; echo "userpw=$?"
    rm -f /root/wex-test-user-password
fi
if ! getent passwd wexhidden >/dev/null; then
    useradd --create-home --comment 'Hidden Test' wexhidden && passwd -d wexhidden >/dev/null
fi
echo "wexhidden=$?"
# wexhidden's empty field must already be in nopasswdlogin when this image is snapshotted: left to the boot-time reconcile,
# the first boot of a phase writes /etc/group and /etc/gshadow and "the boot changed files under /etc" (batch 1147)
if [ -x /usr/local/libexec/wineexplorer/wex-accounts-blank-reconcile ]; then
    /usr/local/libexec/wineexplorer/wex-accounts-blank-reconcile; echo "blankreconcile=$?"
else
    echo "blankreconcile=missing"
fi
mkdir -p /var/lib/AccountsService/users
printf '[User]\nSession=wine-explorer\nXSession=wine-explorer\nSystemAccount=false\n' > /var/lib/AccountsService/users/wexhidden
if [ ! -e /var/lib/lightdm/.wine ] && [ -d /var/lib/lightdm/.wine-logon ]; then
    mv /var/lib/lightdm/.wine-logon /var/lib/lightdm/.wine
fi
# The greeter makes its prefix at its first start; make it now, as wex-greeter.sh does, so its registry can get the
# value (an image without the system role has no logon prefix until then)
if [ ! -e /var/lib/lightdm/.wine/system.reg ]; then
    runuser -u lightdm -- env -u DISPLAY HOME=/var/lib/lightdm WINEPREFIX=/var/lib/lightdm/.wine WINELINKFAKEDLLS=1 \
        WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' WINEDEBUG=-all /usr/local/bin/wine wineboot.exe -u
    runuser -u lightdm -- env HOME=/var/lib/lightdm WINEPREFIX=/var/lib/lightdm/.wine /usr/local/bin/wineserver -w
    echo "logonprefix=$?"
fi
# Wine's text registry format; the logon screen reads the machine hive (system role) or the prefix's own
for hive in /var/lib/wineexplorer/machine/system.reg /var/lib/lightdm/.wine/system.reg; do
    if [ -f "$hive" ] && [ ! -L "$hive" ]; then
        printf '\n%s\n%s\n%s\n' '[Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon\\SpecialAccounts\\UserList] 1700000000' \
            '#time=1d9a0000000000' '"wexhidden"=dword:00000000' >> "$hive"
        echo "userlist=$hive"
    fi
done
rm -f /etc/systemd/system/multi-user.target.wants/wex-test-provision.service /etc/systemd/system/wex-test-provision.service
# /usr changed (a Wine tarball): record that now, so no later boot changes /etc/.updated
/usr/lib/systemd/systemd-update-done; echo "update-done=$?"
# Vintner Boot counted this start as a try; powered off before boot-complete.target, it would stay a failed start and
# bring the failure screen one start early (vfailed), on the generation's last try. Count it as the start it was.
/usr/sbin/vintner bless; echo "bless=$?"
sync
systemctl --no-block poweroff
EOF
} > "$MNT/root/wex-test-provision.sh"
sed -i "s/__WEX_TEST_USER__/$USER_NAME/" "$MNT/root/wex-test-provision.sh"
chmod 755 "$MNT/root/wex-test-provision.sh"
printf '%s\n' '[Unit]' 'Description=Safe Mode test provisioning (installer/tests/safe-mode.sh)' 'After=local-fs.target' \
    'Before=display-manager.service' '' '[Service]' 'Type=oneshot' 'ExecStart=/root/wex-test-provision.sh' \
    > "$MNT/etc/systemd/system/wex-test-provision.service"
mkdir -p "$MNT/etc/systemd/system/multi-user.target.wants"
ln -sf /etc/systemd/system/wex-test-provision.service \
    "$MNT/etc/systemd/system/multi-user.target.wants/wex-test-provision.service"
detach

echo "=== provisioning boot ($(date +%T))"
"${V[@]}" start "$TEST" "${START_ARGS[@]}" >/dev/null || die "QEMU did not start"
if ! wait_off 1500; then   # what it was doing (b1123a's startrec on BIOS, a loaded host): the screen and its journal
    "${V[@]}" shot "$TEST" "$OUT/provision-fail.png" >/dev/null 2>&1
    "${V[@]}" key "$TEST" alt-sysrq-w >/dev/null 2>&1 && sleep 2
    "${V[@]}" key "$TEST" alt-sysrq-s >/dev/null 2>&1 && sleep 3
    "${V[@]}" stop "$TEST" >/dev/null 2>&1; sleep 2
    if attach ro >/dev/null 2>&1; then
        journalctl --directory="$MNT/var/log/journal" -b 0 --no-pager -o short-monotonic > "$OUT/provision-journal.txt" 2>&1
        cp "$MNT/root/wex-test-provision.log" "$OUT/provision.log" 2>/dev/null
        detach
    fi
    die "the provisioning boot did not power off (provision-fail.png, provision-journal.txt, provision.log in $OUT)"
fi
attach ro || die "cannot mount the overlay"
cp "$MNT/root/wex-test-provision.log" "$OUT/provision.log" 2>/dev/null
provisioned() {   # provisioned LINE MESSAGE: the provisioning log has LINE, or the test ends with MESSAGE
    grep -qx "$1" "$OUT/provision.log" || { detach; die "$2 (see $OUT/provision.log)"; }
}
if [ -n "$WINE_TAR" ]; then provisioned 'wine=0' "unpacking the Wine tarball failed"; fi
if [ -n "$WINE_TAR" ] && grep -q '^machine=' "$OUT/provision.log"; then
    provisioned 'machine=0' "updating the machine root after the Wine tarball failed"
fi
if [ "$FILES" = branch ]; then provisioned 'postinst=0' "the postinst's Safe Mode part failed"; fi
[ ! -e "$MNT/boot/grub/grub.cfg" ] || { detach; die "a Vintner Boot install has a GRUB configuration"; }
[ -f "$MNT/etc/vintner/variants.d/advanced.conf" ] \
    || { detach; die "no Advanced Options variant (/etc/vintner/variants.d/advanced.conf)"; }
provisioned 'bless=0' "Vintner Boot did not count the provisioning start"
provisioned 'adminpw=0' "the Administrator account is missing or got no password"
# the logon screen reads the logon prefix's own hive, or the machine hive once the system role serves it (C7)
grep -qE '^userlist=/var/lib/(lightdm/[.]wine|wineexplorer/machine)/system[.]reg$' "$OUT/provision.log" \
    || { detach; die "neither the logon prefix's nor the machine's registry got the SpecialAccounts\\UserList value (see $OUT/provision.log)"; }
grep -q 'wex-safemode-pam-check.sh autologin' "$MNT/etc/pam.d/lightdm-autologin" \
    || { detach; die "/etc/pam.d/lightdm-autologin does not consult the boot mode"; }
[ -L "$MNT/etc/systemd/system/multi-user.target.wants/wex-startup-check.service" ] \
    || { detach; die "wex-startup-check.service is not enabled"; }
detach
fi   # the provisioning

if [ "$BASELINE" = make ]; then
    # Immutable from now on: overlays of it are its only users (QEMU opens a backing file read-only), and the inputs
    # are recorded, so a test with others is refused
    "${V[@]}" stop "$TEST" >/dev/null 2>&1
    inputs_stamp "$SRC_DISK" > "$STATE/baseline.stamp" && echo "$SRC_DISK" > "$STATE/baseline.source" \
        && chmod 444 "$STATE/disk.qcow2" || die "cannot record the baseline"
    echo "PASS: provisioned baseline $TEST of $SOURCE ($FIRMWARE); stages use it with WEX_SAFEMODE_BASELINE=use"
    trap - EXIT
    exit 0
fi

# ---- the phases ----

LOGON_DELAY=usr/lib/systemd/system/lightdm.service.d/wex-test-delay.conf
delay_logon() {   # delay_logon on|off: LightDM starts 90 seconds late for the vfailed phase (outside the records)
    attach rw || return 1
    if [ "$1" = on ]; then
        # the start limit is raised with the delay: LightDM's is systemd's default of 90 s, which a 90 s sleep alone
        # can reach, so the unit failed and restarted with no logon screen (b1130b, b1130c)
        mkdir -p "$(dirname "$MNT/$LOGON_DELAY")" &&
            printf '%s\n' '# installer/tests/safe-mode.sh, vfailed phase only' '[Service]' 'ExecStartPre=/bin/sleep 90' \
                'TimeoutStartSec=180' > "$MNT/$LOGON_DELAY"
    else
        rm -f "$MNT/$LOGON_DELAY"
    fi
    local rc=$?
    detach
    return $rc
}

break_compositor() {   # break_compositor on|off: a wexcomp that exits at once, for the waylandfallback phase, and the
                       # real one back (outside the records)
    local bin=$MNT/usr/local/bin/wexcomp rc
    attach rw || return 1
    if [ "$1" = on ]; then
        mv "$bin" "$bin.wex-test-real" && printf '%s\n' '#!/bin/sh' 'echo "wexcomp replaced by installer/tests/safe-mode.sh" >&2' 'exit 1' > "$bin" \
            && chmod 755 "$bin"
    else
        [ ! -e "$bin.wex-test-real" ] || mv -f "$bin.wex-test-real" "$bin"
    fi
    rc=$?
    detach
    return $rc
}

hide_wine() {   # hide_wine on|off: /usr/local/bin/wine away for the nowine phase, and back (outside the records)
    attach rw || return 1
    if [ "$1" = on ]; then
        mv "$MNT/usr/local/bin/wine" "$MNT/usr/local/bin/wine.wex-test-hidden"
    else
        mv "$MNT/usr/local/bin/wine.wex-test-hidden" "$MNT/usr/local/bin/wine"
    fi
    local rc=$?
    detach
    return $rc
}

uwpxaml_files() {   # uwpxaml_files on|off: the check helper (and WEX_TEST_XAML_ZIP in the component cache) for the
                    # uwpxaml phase; then the helper, its class list and the prepared terms away (outside the records)
    local cache=$MNT/var/cache/winetricks rc
    attach rw || return 1
    if [ "$1" = on ]; then
        install -D -m 755 "$HERE/uwpxaml-check.py" "$MNT$PROBES/uwpxaml-check.py" &&
        if [ -n "$XAML_ZIP" ]; then
            install -d -m 700 -o 0 -g 0 "$cache" "$cache/uwp-xaml" || { detach; return 1; }
            for zip in $XAML_ZIP; do
                install -m 600 -o 0 -g 0 "$zip" "$cache/uwp-xaml/$(basename "$zip")" ||
                    { echo "cannot put $zip in the image's component cache"; detach; return 1; }
            done
        fi
    else
        rm -f "$MNT$PROBES/uwpxaml-check.py" "$MNT/var/tmp/wex-test-uwpxaml-classes.txt" \
            "$MNT/etc/wineexplorer/component-licenses/uwp-xaml.json"
    fi
    rc=$?
    detach
    return $rc
}

overall=0
summary=()
for PHASE in "${PHASES[@]}"; do
    snapshot "$OUT/before-$PHASE.txt" || die "cannot record the configuration before $PHASE"
    if [ "$PHASE" = nowine ]; then hide_wine on || die "cannot hide /usr/local/bin/wine"; fi
    case "$PHASE" in vfailed|vlasttry|vgafailed) delay_logon on || die "cannot hold the logon screen back" ;; esac
    if [ "$PHASE" = waylandfallback ]; then break_compositor on || die "cannot replace wexcomp"; fi
    if [ "$PHASE" = uwpxaml ]; then uwpxaml_files on || die "cannot install the uwp-xaml check"; fi
    echo "=== $PHASE ($(date +%T))"
    ( "phase_$PHASE" ) 2>&1 | tee "$OUT/$PHASE.log"
    rc=${PIPESTATUS[0]}
    if [ "$rc" -ne 0 ]; then
        "${V[@]}" stop "$TEST" >/dev/null 2>&1 || true
    fi
    wait_off 60 || die "$TEST did not stop after $PHASE"
    if [ "$rc" -ne 0 ] && attach rw >/dev/null 2>&1; then diag_clean; detach; fi
    if [ "$PHASE" = nowine ]; then hide_wine off || die "cannot put /usr/local/bin/wine back"; fi
    case "$PHASE" in vfailed|vlasttry|vgafailed) delay_logon off || die "cannot remove the logon delay" ;; esac
    if [ "$PHASE" = waylandfallback ]; then break_compositor off || die "cannot put wexcomp back"; fi
    if [ "$PHASE" = uwpxaml ]; then uwpxaml_files off || die "cannot remove the uwp-xaml check"; fi
    # startrec failed between its changes and their restoration: what it changed is its own, not the boot's
    if [ "$PHASE" = startrec ] && [ -f "$OUT/startrec-restore" ]; then
        startrec_restore || die "cannot put startrec's changes back"
        echo "  startrec stopped before putting its settings back: put back on the stopped disk"
    fi
    # a phase that saved the test account's session and failed before putting it back
    case "$PHASE" in waylandauto|waylanddisplay|waylandshellkeys|waylandlogon|waylandfallback|waylandxlock|waylandshellrestart) saved_session restore || die "cannot put the saved session back" ;; esac
    snapshot "$OUT/after-$PHASE.txt" || die "cannot record the configuration after $PHASE"
    compare=("$OUT/before-$PHASE.txt" "$OUT/after-$PHASE.txt")
    case "$PHASE" in
        wayland*|nowine)   # LightDM saves the session of each logon, and the Safe Mode session puts the account's
                           # choice back (wex-session-choice): the two files are rewritten, so their checksums are
                           # left out, while the saved values (the record's session-choice lines) are compared
            for f in "${compare[@]}"; do
                grep -vE "  (var/lib/AccountsService/users/$USER_NAME|home/$USER_NAME/\.dmrc)\$" "$f" > "$f.compared"
            done
            compare=("${compare[0]}.compared" "${compare[1]}.compared") ;;
    esac
    case "$PHASE" in
        safe|safenet|safecmd|nowine|waylandsafe|waylandcmd)   # XP logs every Safe Mode start (work order C6)
            logged=$(( $(cat "$OUT/after-$PHASE.txt.ntbtlog") - $(cat "$OUT/before-$PHASE.txt.ntbtlog") ))
            echo "  ntbtlog.txt: $logged new driver lines"
            if [ "$rc" -eq 0 ] && [ "$logged" -le 0 ]; then
                echo "FAIL ($PHASE): the Safe Mode start wrote no boot log"
                rc=1
            fi ;;
    esac
    # a file that could not be read on the stopped disk is reported as such, not as a change: its line is left out
    # of both records
    unreadable=$(cat "$OUT/before-$PHASE.txt.unreadable" "$OUT/after-$PHASE.txt.unreadable" 2>/dev/null \
        | sed -n "s/^sha256sum: \(.*\): [^:]*\$/\1/p" | sort -u)
    if [ -n "$unreadable" ]; then
        echo "FAIL ($PHASE): could not read on the stopped disk (not compared):"
        sed 's/^/  /' <<< "$unreadable" | sed -n 1,20p
        for f in "${compare[@]}"; do
            grep -vF -f <(sed 's/^/  /' <<< "$unreadable") "$f" > "$f.readable"
        done
        compare=("${compare[0]}.readable" "${compare[1]}.readable")
        rc=1
    fi
    if ! diff -u "${compare[@]}" > "$OUT/$PHASE-changes.diff"; then
        echo "FAIL ($PHASE): the boot changed files under /etc, /var/lib/AccountsService or a .dmrc:"
        grep '^[-+][^-+]' "$OUT/$PHASE-changes.diff" | sed -n 1,20p
        rc=1
    fi
    if [ "$rc" -eq 0 ]; then summary+=("PASS $PHASE"); else summary+=("FAIL $PHASE"); overall=1; fi
    # the phase's named subresults, under it
    while read -r verdict part; do
        case "$part" in "$PHASE"/*) summary+=("  $verdict $part") ;; esac
    done < <(cat "$OUT/subresults.txt" 2>/dev/null)
done

# The Welcome screen ran (any Safe Mode phase): its prefix is now lightdm's ~/.wine, moved from ~/.wine-logon if
# the image had one (docs/SAFE_MODE_WORKORDER.md C7)
case " ${PHASES[*]} " in
    *" safe "*|*" safenet "*|*" safecmd "*|*" vfailed "*|*" vlasttry "*|*" waylandsafe "*|*" waylandcmd "*)
        if attach ro; then
            # a made prefix has user.reg; under the system role its HKLM is the machine root's (no system.reg)
            if [ -f "$MNT/var/lib/lightdm/.wine/user.reg" ]; then
                if [ -e "$MNT/var/lib/lightdm/.wine-logon" ]; then
                    summary+=("FAIL logon prefix (~/.wine-logon is still there)"); overall=1
                else
                    summary+=("PASS logon prefix (/var/lib/lightdm/.wine)")
                fi
            else
                summary+=("FAIL logon prefix (no /var/lib/lightdm/.wine/user.reg)"); overall=1
            fi
            detach
        else
            summary+=("FAIL logon prefix (cannot mount the overlay)"); overall=1
        fi
        ;;
esac

echo "=== $TEST ($FIRMWARE, Safe Mode files: $FILES)"
printf '%s\n' "${summary[@]}"
if [ "$overall" -eq 0 ]; then
    echo "PASS: Safe Mode test; evidence in $OUT"
else
    echo "FAIL: Safe Mode test; evidence in $OUT"
fi
exit "$overall"
