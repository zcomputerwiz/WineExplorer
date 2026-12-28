# Control Panel

Goal: the Control Panel of Windows XP, with applets that work. An applet that makes no sense in Wine on Linux is left
out; an option inside an applet that cannot work is shown grayed out (disabled), as Windows does for options a policy
or the hardware rules out. References: `references/screenshots/control_panel/` (XP VM), ReactOS `dll/cpl/*` (may be
ported).

## The folder
Windows XP opens Control Panel (`control.exe`, Start menu, My Computer's "Control Panel" link) as an Explorer folder
window, `::{20D04FE0-3AEA-1069-A2D8-08002B30309D}\::{21EC2020-3AEA-1069-A2DD-08002B30309D}`, in Category View
("Pick a category") with a "Switch to Classic View" task. Stock Wine's `control.exe` opens its own applet window.

1. `control.exe` with no applet opens the Control Panel folder in Explorer (classic view first: shell32's folder).
2. Category View: the nine categories and their task pages, drawn natively in our Explorer window like the task pane ("Category View" below).

## Category View
Built (`src/dlls/wexbrowse/control_categories.c`). Written from what Windows XP is known to do, not measured. What an XP machine should still say is at the end of this section.

### What the window shows
A **home page** and a **page for each category**, in the place of the folder's icons. Everything else of the window stays: menus, toolbar,
address bar, Folders, Search. The pages are one window of ours (`src/dlls/wexbrowse/control_categories.c`); the folder's own view stays
behind it, without a size, as it does behind the Search Results.

- **Home page**: the heading "Pick a category" and the nine categories in two columns, each a 48 pixel picture and a name. A window too
  narrow for two columns gets one, and what does not fit scrolls. The order, read down the first column and then the second: Appearance
  and Themes; Network and Internet Connections; Add or Remove Programs; Sounds, Speech, and Audio Devices; Performance and Maintenance |
  Printers and Other Hardware; User Accounts; Date, Time, Language, and Regional Options; Accessibility Options.
- **Two categories have no page** and open their applet at once: Add or Remove Programs, User Accounts.
- **Category page**: the category's picture and name; "Pick a task..." with the task links, each with an arrow; "or pick a Control Panel
  icon" with the applets, 32 pixel icons in two columns. Applets open with one click, as every link here does.
- Security Center, the tenth category of Service Pack 2, is left out with its applet (the table below).

### The left pane
| Page | Group "Control Panel" | Group "See Also" |
|---|---|---|
| Home | Switch to Classic View | Windows Update; Help and Support (gray, OS-13); Other Control Panel Options, when there are any |
| Classic view | Switch to Category View | Windows Update; Help and Support (gray) |
| A category | - | the category's own, in the table below |

XP's group "Troubleshooters" is left out: it holds pages of Help and Support, which we do not have. "Other Control Panel Options" is a page
like a category's, without tasks, with every applet that no category names. So an applet that a program installs can always be reached.

### Tasks, icons and See Also
*Gray* means: shown, with XP's words, disabled. An icon that is not there is not drawn; a gray icon would only say that a program is missing.

| Category | Tasks | Icons | See Also |
|---|---|---|---|
| Appearance and Themes | Change the computer's theme; Change the desktop background; Choose a screen saver (*gray*, OS-11); Change the screen resolution | Display; Folder Options; Taskbar and Start Menu | Fonts; Mouse Pointers; High Contrast; User Account Picture |
| Network and Internet Connections | Set up or change your Internet connection; Create a connection to the network at your workplace; Set up or change your home or small office network; Set up a wireless network for a home or small office; Change Windows Firewall settings (all *gray*: NetworkManager and the distribution's tools do this, as in Network Connections) | Internet Options; Network Connections | My Network Places; Printers and Other Hardware; Remote Desktop (*gray*); Phone and Modem Options (*gray*) |
| Sounds, Speech, and Audio Devices | Adjust the system volume; Change the sound scheme; Change the speaker settings | Sounds and Audio Devices | Accessibility Sound Options; Advanced Volume Controls |
| Performance and Maintenance | See basic information about your computer; Adjust visual effects; Free up space on your hard disk; Back up your data (both *gray*, OS-14); Rearrange items on your hard disk to make programs run faster (*gray*) | Administrative Tools; Automatic Updates; Power Options; System | File Types; System Restore (*gray*) |
| Printers and Other Hardware | View installed printers or fax printers; Add a printer | Game Controllers; Keyboard; Mouse; Printers and Faxes | Add Hardware (*gray*); Display; Sounds, Speech, and Audio Devices; Power Options; System |
| Date, Time, Language, and Regional Options | Change the date and time; Change the format of numbers, dates, and times; Add other languages | Date and Time; Regional and Language Options | Scheduled Tasks (*gray*, OS-24) |
| Accessibility Options | Adjust the contrast for text and colors on your screen; Configure Windows to work for your vision, hearing, and mobility needs (the applet; XP's wizard does not exist here) | Accessibility Options | Magnifier; On-Screen Keyboard (both *gray*) |

A task opens the page of the applet that it is about, not only its first one. For this `mmsys.cpl` and `main.cpl` learn the page number after
the applet (`mmsys.cpl,,1`), which the other applets of ours have.

### Where the icons come from
The folder itself (`cpanelfolder.c`) lists the applets, and the page takes the list of the folder's view behind it, so no applet is loaded
twice. An applet is known by its file in the system's directory, Folder Options and Network Connections by their class, never by the name,
which is translated. So a category shows only what is there. Everything else, also a `desk.cpl` in a program's own folder, is under Other
Control Panel Options. `NoFolderOptions` takes Folder Options and File Types away. `DisallowCpl` and `RestrictCpl` do nothing in Wine's
folder, and so nothing here (`OPEN_STEPS.md`, OS-167).
Not in the folder, and added by the page: Printers and Faxes, Taskbar and Start Menu, Administrative
Tools (the Start menu's folder, OS-24). Display, Internet Options, Regional and Language Options and Add or Remove Programs have XP's name
here, although Wine's applets call themselves otherwise until OS-24. A category's picture is the icon of one of its applets, from the icon pack in use: no new art.

### Going back and forth
- Back on a category's page returns to the home page, Forward then to the category; Back on the home page leaves the Control Panel. Up on a
  category's page is the home page too. Back into the Control Panel from a folder that a category opened shows that category again.
- The title, the address box and the window's icon follow: "Appearance and Themes", else "Control Panel".
- Keyboard: Tab, Shift+Tab and the arrows move over the links that are not gray, Enter and Space open, Backspace is Back.
- The status bar is empty; View's five views are gray, and so is what needs a selected file.

### Which of the two views opens
1. The policy `ForceClassicControlPanel` (`Policies\Explorer`, of the computer or the user): 1 is classic, 0 is the categories. The link that
   switches is then not there. Listed in `gpedit`.
2. Folder Options, "Use Windows classic folders": classic, because there is no left pane to switch back in.
3. The last choice of the user, `Explorer\ControlPanel`, `StartupPage`: 0 is the categories, 1 is classic. The name is that of later Windows.
4. Nothing set: **the categories**, as on XP.

### Colours
A visual style with the blue pane gets XP's: a blue page with white names. Every other style, dark ones, Windows Classic and high contrast get
the window's colour with the system's text and link colours. All values are in one place at the top of `control_categories.c`.

### To be measured on an XP machine
The page's blue, the colours and sizes of heading and names, the pixel distances; whether the address box has the category's name; whether
Up on a category goes to the home page; the words of the two lines above tasks and icons; the text of the status bar.

### Test
`scripts/wexbuild-root/x11-control-categories.sh`: both views and the switch between them, the policy, every page's links against the table
above, the program each task starts, Back, Forward and Up, the keyboard, an applet no category knows, a narrow window, 144 DPI; 64 and 32 bit. Passed on 2026-12-27, both.

## Applets (XP Professional, classic view)
| XP item | Here | Plan |
|---|---|---|
| Accessibility Options (`access.cpl`) | ours (ReactOS port, batch 1275) | works on X11; what is left: `OPEN_STEPS.md` OS-26 |
| Add Hardware (`hdwwiz.cpl`) | - | left out: Linux finds hardware itself |
| Add or Remove Programs (`appwiz.cpl`) | Wine's ("Add/Remove Programs") | XP name; XP look later (left band: Change or Remove / Add New / Windows Components / Program Access and Defaults) |
| Administrative Tools | missing here; a folder of the Start menu's Programs (Event Viewer, Wine Configuration) | folder of the tools that exist (Data Sources (ODBC)); `OPEN_STEPS.md` OS-24 |
| Automatic Updates (`wuaucpl.cpl`) | ours | the window is done (stage U3) and gray until `wex-update.service` ships, which is in work (`docs/UPDATES_WINDOWS.md`, `OPEN_STEPS.md` OS-77) |
| Date and Time (`timedate.cpl`) | ours | done |
| Display (`desk.cpl`) | ours | done |
| Folder Options | ours, in shell32 | done (batch 1266): General, View, File Types; no Offline Files tab |
| Fonts | missing | the Fonts folder (`C:\windows\Fonts`); `OPEN_STEPS.md` OS-24 |
| Game Controllers (`joy.cpl`) | Wine's | keep |
| Internet Options (`inetcpl.cpl`) | Wine's ("Internet Settings") | XP name |
| Keyboard, Mouse (`main.cpl`) | ours | done |
| Network Connections (`ncpa.cpl`) | ours | done (shell folder `{7007ACC7-3202-11D1-AAD2-00805FC1270E}` in `netshell.dll`, opened by `ncpa.cpl` in Explorer with Network Tasks pane; lists NetworkManager Ethernet, Wi-Fi, VPN, and user-made bridges; Status/Details, Enable/Disable, Rename, Repair with DHCP renew and `systemd-resolved` cache flush, per-connection tray icon and limited-connectivity notification, TCP/IPv4 and IPv6 properties with validation and `Update2`/`Reapply`; Create a New Connection, Configure, Install, Uninstall, WINS, Options, Firewall, and ICS are grayed with reasons) |
| Network Setup Wizard | - | left out: NetworkManager |
| Phone and Modem Options (`telephon.cpl`) | - | left out: no TAPI devices |
| Power Options (`powercfg.cpl`) | ours | done; Alarms and UPS pages missing ("Power schemes" below) |
| Printers and Faxes | Wine's Printers folder | lists the CUPS printers and adds one (batch 1275); `scripts/printers-check.sh` tests printing, not the folder |
| Regional and Language Options (`intl.cpl`) | ReactOS port | formats and location use Wine user locale overrides; non-Unicode system locale, code-page installation, and input-method controls are disabled; Languages > Details is gray because the keyboard layouts come from the system |
| Scanners and Cameras | - | left out for now (SANE later) |
| Scheduled Tasks | - | later (Wine's task scheduler; `OPEN_STEPS.md` OS-24) |
| Security Center, Windows Firewall | - | left out: not Windows' firewall or antivirus |
| Sounds and Audio Devices (`mmsys.cpl`) | ours | done, the sockets of a sound card included (`OPEN_STEPS.md` OS-135) |
| Speech (`sapi.cpl`) | - | later, if Wine's SAPI speaks |
| System (`sysdm.cpl`) | ours | done |
| Taskbar and Start Menu | in Explorer | Control Panel item opening the taskbar properties |
| User Accounts (`nusrmgr.cpl`) | ours | XP's task pages, section "User Accounts" below; no password hints, no Passport |
| Wireless Network Setup Wizard | - | left out: Network Connections handles wireless (saved client profiles are reused without re-asking for the key unless a join fails, in which case the key fields are shown with empty keeping the saved key) |

## Validation (2026-10-09)

The applet, kernelbase locale override, Control Panel launcher, Explorer, and wineserver build successfully.
The applet icon matches the ReactOS resource and is cataloged in the asset manifest.

The built Regional Options applet was launched in the VM and displayed the current locale's number,
currency, time, and date samples. Its controls were closed without applying changes.

## Date and Time: Internet Time (2026-11-22)

The Internet Time tab shows what the time service does and opens "Change settings..." (the dialog of Windows 7 and later):
the check box is timedated's SetNTP (`WexTimedateSetNtp`), the server box writes `/etc/systemd/timesyncd.conf.d/90-wineexplorer.conf`
through the root service `org.wineexplorer.TimeSync1` (`scripts/wex-timesync1.py`, D-Bus activated, polkit action
`org.wineexplorer.timesync1.set-servers`, `auth_admin_keep`, as timedate1's own changes), and Update now restarts
`systemd-timesyncd`, which synchronises when it starts. A computer without timedated or timesyncd shows the tab with the
controls gray and says the time service is missing. Tests: `scripts/test_timesync1.py`; end to end with a fake
PolicyKit1 and timedate1 on the system bus (2026-11-22, dev build): check box, server list, drop-in and service restart
all took effect, and the tab showed the new state.

## Sound (2026-12-23)

Everything that sets or shows a volume goes through `wexhost`'s `WexAudio*` functions (`src/dlls/wexhost/audio.c`), a client
of the pulse protocol: `sndvol32`, the speaker in the notification area (`stobject`) and `mmsys.cpl` (2026-12-27). Its Audio page lists the server's devices with their
names; Apply makes the chosen one the default, which the server keeps, and the programs that play on the default device move to it. Two devices with
the same name get a number as on Windows ("2- Speakers"). A sound card has one profile at a time, and the server a device only for what that one has. The page also lists the
card's other sockets where something is plugged in (`WEX_AUDIO_OTHER_PORTS`), named as on Windows 10 ("Headphones (Built-in Audio)"); choosing one turns the
card to a profile that has it and keeps the microphone, and then to the socket. WirePlumber puts back the socket it remembers a moment after a change of
the profile, so `audio.c` waits until the chosen one stays (about half a second); if it does not within three seconds, the card gets its old profile back. A
Bluetooth headset is such a card too: choosing its microphone turns it to the telephone profile, and what it plays then sounds
like a telephone (by the code; no headset was tried). Windows does much the same. Why libpulse:

- PipeWire (`pipewire-pulse`) and PulseAudio both speak it, and `winepulse.drv` needs the library anyway, so there is no
  new dependency; the PipeWire library would leave PulseAudio out, and there is no D-Bus interface;
- Windows' own interface, `IAudioEndpointVolume` (`mmdevapi`), which the tray used until now, has no balance, no change
  notification and no other programs' streams in Wine, and does nothing for 32-bit programs.

The library is loaded at run time. A subscription (`WexHostSubscribe` with `WEX_HOST_CHANGE_AUDIO`) replaces the look
twice a second. A computer without a sound device has no speaker icon, and Volume Control says so and ends, as on XP; the
server's stand-in device (`auto_null`, "Dummy Output") does not count as one.

## Power schemes (2026-12-23)

`powercfg.cpl` keeps the schemes where XP does, `HKCU\Control Panel\PowerCfg` (the layout is in
`src/include/wexpowercfg.h`; hibernation times, which XP has in the machine's hive, are values of ours next to them).
`stobject`, which lives as long as the shell, applies the active one (`powerpolicy.c`):

| Setting | Done by |
|---|---|
| Turn off monitor | the X server (DPMS); `WexMonitorTimeoutSet` |
| System standby, hibernation | every half minute the shell compares the X server's idle time (`WexIdleGet`: input of all programs) and asks logind; only when that needs no password and this session is the one on the screen, and not while a program plays sound or holds a logind inhibitor for `sleep` or `idle` |
| Processor | power-profiles-daemon: Always On `performance`, Max Battery on batteries `power-saver`, else `balanced` |
| Prompt for password on resume | a logind delay inhibitor; at `PrepareForSleep` LightDM's `Lock`, then the inhibitor goes |
| Hard disks, power button, lid | not ours: gray, with the reason in the page |

A full-screen program that plays sound keeps the monitor on, and so do Linux programs through the X server. Windows
programs ask with `SetThreadExecutionState` or `PowerSetRequest` (OS-22). The wineserver keeps the requests and sets an event at
a change; `powerpolicy.c` waits for it and passes them on, at most once a second:

| Asked for | The shell |
|---|---|
| the display, held | holds the monitor (`WexMonitorHold`: `XScreenSaverSuspend`, without libXss DPMS is off meanwhile) and does what stands in the next line |
| the system or the away mode, held | no standby by itself, and logind's lock `idle` in block mode (`WexIdleInhibit`), which other sessions see. Not `sleep`: Stand by and the lid work as before |
| one call without `ES_CONTINUOUS` | the time without input starts again (display: `WexIdleReset`, which does not switch on a monitor that is off) |

A service on an installed computer runs under session 0's own wineserver. There the service `Power` (`src/programs/wexpower`, in
session 0 only, as `LocalService`) holds the same lock while a service asks for the system; a request for the display counts for nothing there (Windows was
not measured). A single call of a service holds it for two minutes. The shell looks
for the lock every half minute while nobody uses the computer, and standby waits its full time from the last look that found one.
logind gives this lock to every account without a question, also when nobody is logged on, and takes it back when
the process ends (looked at on Debian 13, systemd 257). In a Wayland session monitor, standby and hibernation
are gray: `wexcomp` has the protocols (`ext-idle-notify-v1`, `wlr-output-power-management-v1`), `wexhost` no client yet.

Test of both: `scripts/audio-power-check.sh` (a PulseAudio of its own, Xorg with the dummy driver, and
`scripts/power-fake-bus.py` for logind, UPower, power-profiles-daemon and LightDM). What programs ask for:
`scripts/wexbuild-root/x11-power-requests.sh`; the service in a session 0 of its own: section `s0_power` of
`scripts/test_sysrun_server.sh`.

## User Accounts, Change Password, Windows Security (2026-12-23)

`src/dlls/nusrmgr.cpl` is one window with a page at a time, tasks as links, as on XP. XP's is a web page with script; here the pages are
made of ordinary controls in a dialog, so Tab, Enter and Esc work and there is no template per page.

| Task | How |
|---|---|
| the list | the logon screen's (`WexUsersList`) without the accounts it hides (`SpecialAccounts\UserList`, the built-in Administrator: `wex_account_hidden` in `wexlogon.h`, which logonui uses too), so both show the same people |
| create, name, type, another user's password, delete and keep the files | netapi32, as Computer Management: the accounts service of session 0 decides (`LOCAL_USERS_DESIGN.md`). Needs an elevated administrator: the first such task opens the window again through the elevation prompt, at that task |
| the picture | AccountsService `SetIconFile` (`WexAccountSetPicture`): the own one without a question, another user's after polkit's password dialog. Twelve pictures drawn from shell32's icons, or any file. The Welcome screen and the Start menu show it |
| delete with the files | `netapi32`'s private `WexNetUserDel(..., TRUE)` through the accounts service and `wex-accountsd` (same rules as keeping files, `LOCAL_USERS_DESIGN.md`). Because removing a home folder with its Wine prefix can take minutes, the helper runs `DeleteUser(id, true)` asynchronously and waits about 8 s; if it is still running it returns `WEXA_DELETE_PENDING` (`ERROR_IO_PENDING`) and User Accounts says the deletion is in progress and refreshes the list. Kept files stay in the account's home folder (XP copies the desktop and My Documents to the administrator's desktop) |
| the own password | the old password is asked, `passwd` changes it (`WexPasswordChange`; the reasons are in `LOCAL_USERS_DESIGN.md`, "The own password") |
| no password | an administrator's; the own one is asked for first, and the data that `CryptProtectData` keeps with it is prepared to open without one (`LOCAL_USERS_DESIGN.md`, "Removing the own password"). A blank password works at the logon screen only (`BLANK_PASSWORDS.md`); a computer that refuses it asks for a password when an account is created |
| Change the way users log on or off | Winlogon's `LogonType` and `AllowMultipleTSSessions`: the logon screen, Ctrl+Alt+Delete and the Log Off dialog read them |

A new account's logon name is made from the name typed, as Setup does it, and can be changed before the account is made; later only the
name shown changes, and the window says so.

**Change Password** (`src/dlls/msgina/security.c`) is one dialog for User Accounts and Windows Security. **Windows Security** comes with
Ctrl+Alt+Delete (a hotkey of the shell; for Linux programs a grab, `shellkeys.c`) when the classic logon is on, else the Task Manager, as on
XP. Nothing depends on the keys: Windows+L, the Start menu, the taskbar's menu and User Accounts do the same.

Tests: `scripts/user-accounts-check.sh` (`W=BUILD`, root, no VM: every task through the dialogs, with stand-ins for AccountsService, the
accounts service and `passwd`) and `scripts/test_password_exchange.sh` (no Wine: the exchange with `passwd`, also with the machine's own).

## Root services on the system bus (2026-11-23)

Settings that belong to root and have no systemd service of their own go through a D-Bus activated root service of
ours: `org.wineexplorer.Boot1` (Startup and Recovery) and `org.wineexplorer.TimeSync1` (Internet Time). What they have
in common is one module, `scripts/wexrootsvc.py` (installed in `/usr/local/lib/wineexplorer/python`); a service holds
only its methods and properties:

- errors: `Refused` is `org.wineexplorer.NAME.Error.InvalidArgs`, `Failed` is `.Failed` with the service's message,
  and polkit's no is `.NotAuthorized`, or `.Cancelled` when the password dialog was dismissed;
- a change (`Service.change`) checks its arguments first, so a value the service would refuse is answered before a
  password is asked, then polkit's action for the caller (`auth_admin_keep`, as hostname1 and timedate1: no second
  notion of administrator), then does the work; reading (`Get`, `GetAll` from `properties()`) needs nothing;
- the service ends after a minute without calls, never while a change waits for polkit.

The client is wexhost's unix side (`src/dlls/wexhost/unixlib.c`): every call goes through `call_bus`, whose
`call_timeout` decides the time a call may take (reads of our services two and a half minutes, because Boot1 asks
vintner; their changes no limit of ours, because they wait for the password dialog and bound their own work; other
reads five seconds, other changes two minutes), and `map_error` maps the four error kinds the same way for every name
under `org.wineexplorer.`. A new root service needs a bus name there, a polkit action and its D-Bus and systemd files.
Tests: `scripts/test_wexrootsvc.py` (the frame, and TimeSync1 on a private bus with a polkit of its own).
