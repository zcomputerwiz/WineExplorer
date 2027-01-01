/*
 * WineExplorer host services: typed access to Linux system services over D-Bus
 * (systemd timedate1, polkit authentication agent, ...).  See docs/DBUS_PLAN.md.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#ifndef __WINE_WEXHOST_H
#define __WINE_WEXHOST_H

#include <windef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* set on a shell host while it is full screen: wexhost leaves its SC_RESTORE and SC_MAXIMIZE to the shell */
#define WEX_FULLSCREEN_HOST_PROP u"__wex_fullscreen"

#define WEX_TZ_NAME_MAX   64
#define WEX_COOKIE_MAX    128
#define WEX_USER_MAX      64
#define WEX_PASSWORD_UTF8_MAX 512   /* every password in UTF-8, with its end: 127 characters of three bytes fit */
#define WEX_TEXT_MAX      256
#define WEX_MAX_IDENTITIES 8

/* Return values are Win32 error codes: ERROR_SUCCESS, ERROR_ACCESS_DENIED (polkit refused or the prompt was
 * dismissed), ERROR_CANCELLED, ERROR_NOT_SUPPORTED (service or D-Bus missing), ERROR_GEN_FAILURE. */

typedef struct
{
    char timezone[WEX_TZ_NAME_MAX];   /* IANA name, e.g. "America/Chicago" */
    BOOL ntp_enabled;
    BOOL can_ntp;
    BOOL ntp_synchronized;
    BOOL local_rtc;
} WEX_TIMEDATE;

DWORD WINAPI WexTimedateGet( WEX_TIMEDATE *info );
/* The Set calls may wait on polkit while the user types a password; the owner window is disabled and its
 * messages are pumped meanwhile. */
DWORD WINAPI WexTimedateSetTime( HWND owner, INT64 unix_usec_utc, BOOL relative );
DWORD WINAPI WexTimedateSetTimezone( HWND owner, const char *iana_name );
DWORD WINAPI WexTimedateSetNtp( HWND owner, BOOL enable );
/* Newline separated list of IANA names; *needed gets the required size (including NUL). */
DWORD WINAPI WexTimedateListTimezones( char *buffer, DWORD size, DWORD *needed );

/* power actions: login1 and the display manager */
#define WEX_POWER_SHUTDOWN   0
#define WEX_POWER_REBOOT     1
#define WEX_POWER_SUSPEND    2
#define WEX_POWER_HIBERNATE  3
#define WEX_POWER_LOGOFF     4   /* end this login session (login1 TerminateSession) */
#define WEX_POWER_SWITCHUSER 5   /* show the display manager's greeter, the session stays (LightDM or GDM) */
#define WEX_POWER_LOCK       6   /* lock the session: show the greeter, the session stays (LightDM) */

#define WEX_POWER_NO         0
#define WEX_POWER_YES        1
#define WEX_POWER_CHALLENGE  2   /* allowed after authentication */

DWORD WINAPI WexPowerCan( DWORD action, DWORD *result );
DWORD WINAPI WexPowerDo( HWND owner, DWORD action );

/* battery and AC: UPower (the aggregated "display device") */
typedef struct
{
    BOOL  has_battery;
    BOOL  on_battery;          /* running on battery (AC unplugged) */
    DWORD percent;
    DWORD state;               /* UPower: 1 charging, 2 discharging, 3 empty, 4 fully charged */
    int   seconds_to_empty;    /* -1 unknown */
    int   seconds_to_full;
} WEX_BATTERY;

DWORD WINAPI WexBatteryGet( WEX_BATTERY *info );

/* Subscribe before reading the initial snapshot. Notifications post a change
 * counter in wParam and a Win32 transport error in lParam. Unsubscribe before destroying
 * the window. Posted notifications are hints: always re-read the full state. */
#define WEX_HOST_CHANGE_NETWORK 0x01
#define WEX_HOST_CHANGE_POWER   0x02
#define WEX_HOST_CHANGE_AUDIO   0x04   /* a sound device or a program's stream: read WexAudioList again */
#define WEX_HOST_CHANGE_SLEEP   0x08   /* the computer goes to sleep or woke up: WexSleepDelay says which */
#define WEX_HOST_CHANGE_UPDATE  0x10   /* the state of the updates: read WexUpdateStatus again */
DWORD WINAPI WexHostSubscribe( HWND window, UINT message, DWORD changes );
void WINAPI WexHostUnsubscribe( HWND window );

/* Which WineExplorer is installed: /usr/lib/wineexplorer/release, written by installer/package-wine.sh. Printable ASCII.
 * stage, build (digits) and package may be empty. text is what to show: "WineExplorer 1.0 Preview (Build 1276)".
 * Without our package, or with a file that is none, an error and all fields empty. The structure never changes, its size
 * neither: programs without this header have a copy of it (Wine's winver), and the call does not get a size. */
typedef struct { char name[32]; char version[32]; char stage[32]; char build[16]; char package[96]; char text[160]; } WEX_RELEASE;

DWORD WINAPI WexReleaseGet( WEX_RELEASE *info );

/* computer name: hostname1 */
typedef struct { char static_name[64]; char pretty_name[128]; char transient_name[64]; } WEX_HOSTNAME;

DWORD WINAPI WexHostnameGet( WEX_HOSTNAME *info );
/* the computer's name (ERROR_INVALID_PARAMETER when it is none: wexhostname.h) or, with pretty, its description, any text */
DWORD WINAPI WexHostnameSet( HWND owner, const char *name, BOOL pretty );

/* startup and recovery (sysdm.cpl): org.wineexplorer.Boot1, scripts/wex-boot1.py */
#define WEX_BOOT_TIMEOUT_MAX 999
#define WEX_BOOT_OPTIONS_MAX 4096

typedef struct
{
    char  os_name[64];          /* the boot menu's entry */
    BOOL  has_loader;           /* Vintner Boot answers: the menu timeout can be set */
    DWORD menu_timeout;         /* seconds the boot menu shows; 0: hidden (a key held at start opens it) */
    BOOL  recovery_enabled;     /* a failed start shows the "did not start successfully" screen (off: starts normally) */
    DWORD recovery_timeout;     /* seconds that screen counts down; kept while it is turned off, as on XP */
    BOOL  auto_restart;         /* restart after a system failure (kernel.panic) */
    BOOL  has_options;          /* the kernel command line's options can be read and changed */
    char  options[2048];        /* the options (/etc/kernel/cmdline), separated by spaces */
} WEX_BOOT;

DWORD WINAPI WexBootGet( WEX_BOOT *info );
/* Changes what differs; polkit asks for an administrator's password. message (may be NULL) gets the reason of a
 * failure. */
DWORD WINAPI WexBootSet( HWND owner, DWORD menu_timeout, BOOL recovery_enabled, DWORD recovery_timeout,
                         BOOL auto_restart, char *message, DWORD message_size );
/* The kernel command line's options as text (lines starting with # are comments), published as a new generation
 * (vintner cmdline set), which falls back by itself if it does not start. */
DWORD WINAPI WexBootSetOptions( HWND owner, const char *text, DWORD *generation, char *message, DWORD message_size );

/* Internet Time's servers (timedate.cpl): org.wineexplorer.TimeSync1, scripts/wex-timesync1.py. Turning network time
 * on or off is WexTimedateSetNtp; these name the servers and ask for a synchronisation now. polkit asks for an
 * administrator's password. */
#define WEX_TIMESYNC_SERVERS_MAX 1024
/* The servers in effect, separated by spaces; empty: the distribution's defaults. */
DWORD WINAPI WexTimeSyncGet( char *servers, DWORD size );
/* servers: space separated host names or addresses (at most 8); empty removes the setting. Restarts the time service,
 * so the clock is synchronised against the new servers at once. */
DWORD WINAPI WexTimeSyncSetServers( HWND owner, const char *servers );
/* Synchronise the clock now (restarts the time service). */
DWORD WINAPI WexTimeSyncNow( HWND owner );

/* A file operation in folders of Linux that belong to root: org.wineexplorer.Files1, scripts/wex-files1.py. polkit asks
 * for an administrator's password, every time. verb: "copy", "move", "delete" or "rename"; sources: Unix names, UTF-8, each
 * ended by a null and one more at the end; target: the folder (or the new name), "" for a delete. replace: existing files
 * may be replaced. message receives the service's own text when something went wrong. */
DWORD WINAPI WexFilesRun( HWND owner, const char *verb, const char *sources, const char *target, BOOL replace,
                          char *message, DWORD message_size );

/* the app-service broker's session starter (docs/uwp/APP_SERVICES.md); windows.applicationmodel finds it by name */
DWORD WINAPI WexAppServiceStartBroker( void );

/* Updates (wuaucpl.cpl, sysdm.cpl, wupdmgr.exe, stobject): org.wineexplorer.Update1 (docs/UPDATES_WINDOWS.md). */
#define WEX_UPDATE_MODE_OFF      0
#define WEX_UPDATE_MODE_NOTIFY   1
#define WEX_UPDATE_MODE_DOWNLOAD 2
#define WEX_UPDATE_MODE_AUTO     3

#define WEX_UPDATE_INSTALL_RESTART 0
#define WEX_UPDATE_INSTALL_OFF     1

#define WEX_UPDATE_MAX_ITEMS   32
#define WEX_UPDATE_MAX_HISTORY 32

typedef struct
{
    char   name[96];
    char   current_version[48];
    char   new_version[48];
    UINT64 size_bytes;
    char   summary[208];       /* one line, plain text, at most 200 chars */
    char   notes[8192];        /* longer release notes, plain text, at most 8 KB */
    char   state[16];          /* "due", "downloading", "ready", "later", "held-back", "failed" */
} WEX_UPDATE_ITEM;

typedef struct
{
    INT64 timestamp;           /* Unix UTC seconds */
    char  name[96];
    char  version[48];
    char  action[24];          /* "install", "rollback", "check" */
    char  result[24];          /* "ok", "failed", "cancelled" */
} WEX_UPDATE_HISTORY_ITEM;

typedef struct
{
    DWORD  mode;               /* WEX_UPDATE_MODE_* */
    DWORD  day;                /* 0 every day, 1..7 Sunday..Saturday */
    DWORD  hour;               /* 0..23 */
    BOOL   can_configure;
    INT64  last_check;         /* Unix UTC seconds, 0 if never */
    char   state[24];          /* "idle", "checking", "no_updates", "available", "downloading", "ready", "waiting_restart", "error" */
    BOOL   has_updates;
    BOOL   index_stale;
    BOOL   restart_required;
    BOOL   ready_to_install;
    char   install_mode[16];   /* "", "restart", "off" */
    BOOL   can_cancel;
    DWORD  progress_percent;   /* 0..100 */
    UINT64 downloaded_bytes;
    UINT64 total_bytes;
    char   current_item[96];
    char   error_code[32];
    char   error_detail[256];
    DWORD  update_count;
    WEX_UPDATE_ITEM updates[WEX_UPDATE_MAX_ITEMS];
    DWORD  history_count;
    WEX_UPDATE_HISTORY_ITEM history[WEX_UPDATE_MAX_HISTORY];
} WEX_UPDATE_STATUS;

DWORD WINAPI WexUpdateStatus( WEX_UPDATE_STATUS *status );
DWORD WINAPI WexUpdateSetSettings( HWND owner, DWORD mode, DWORD day, DWORD hour, char *message, DWORD message_size );
DWORD WINAPI WexUpdateCheck( void );
DWORD WINAPI WexUpdateDownload( void );
DWORD WINAPI WexUpdateInstallAtRestart( DWORD power_mode );
DWORD WINAPI WexUpdateCancel( void );

/* network: NetworkManager */
#define WEX_NET_ETHERNET 1
#define WEX_NET_WIFI     2

typedef struct
{
    BOOL  present;            /* an Ethernet or Wi-Fi device exists */
    DWORD type;               /* WEX_NET_* */
    DWORD state;              /* NetworkManager device state, 100 = activated */
    BOOL  connected;
    char  ifname[32];
    char  driver[32];
    char  ssid[64];           /* Wi-Fi: network joined */
    DWORD signal;             /* Wi-Fi: 0..100 */
    DWORD speed_mbps;         /* link speed, 0 if unknown */
} WEX_NET_STATUS;

typedef struct
{
    char  ssid[64];
    DWORD strength;           /* 0..100 */
    BOOL  secured;
    BOOL  connected;
    BOOL  sae_only;           /* WPA3-only network */
    char  security[24];       /* "WPA2-PSK", "WPA3", ... empty when open */
    BOOL  saved;              /* a saved profile exists in NetworkManager */
} WEX_WIFI_AP;

DWORD WINAPI WexNetGetStatus( WEX_NET_STATUS *status );
DWORD WINAPI WexNetScanWifi( WEX_WIFI_AP *aps, DWORD max, DWORD *count );
/* Can this computer use wireless networks? */
#define WEX_WIFI_NONE      0   /* no wireless adapter was found */
#define WEX_WIFI_NO_DRIVER 1   /* there is one, without a driver or its firmware */
#define WEX_WIFI_SWITCH    2   /* off by a switch or a key of the computer */
#define WEX_WIFI_OFF       3   /* off by NetworkManager; WexNetAction turns it on */
#define WEX_WIFI_READY     4
DWORD WINAPI WexNetWifiState( DWORD *state );
DWORD WINAPI WexNetDisconnect( void );
DWORD WINAPI WexNetEnable( void );

/* Network Connections (netshell.dll): the computer's adapters, and the profiles of NetworkManager that are connections of
 * their own (VPN, and a bridge, bond or VLAN a person made). A connection is named by its key. */
#define WEX_NET_VPN      3
#define WEX_NET_BRIDGE   4

#define WEX_NET_STATE_DISABLED      0
#define WEX_NET_STATE_UNPLUGGED     1
#define WEX_NET_STATE_DISCONNECTED  2   /* Wi-Fi without a network, Ethernet without an address, a VPN not connected */
#define WEX_NET_STATE_CONNECTING    3
#define WEX_NET_STATE_ACQUIRING     4   /* waits for an address */
#define WEX_NET_STATE_CONNECTED     5
#define WEX_NET_STATE_DISCONNECTING 6

typedef struct
{
    char  key[64];            /* an adapter's interface name, a profile's UUID */
    DWORD type;               /* WEX_NET_* */
    DWORD state;              /* WEX_NET_STATE_* */
    BOOL  managed;            /* NetworkManager looks after it: it can be enabled, disabled and repaired */
    BOOL  has_profile;        /* it has settings to read and change (WexNetGetIp, WexNetSetIp) */
    BOOL  limited;            /* limited or no connectivity */
    char  ifname[32];         /* empty: none known */
    char  name[128];          /* VPN and bridge: the profile's name in NetworkManager; adapters have none there */
    char  driver[32];
    char  hwaddr[24];
    char  ssid[64];           /* Wi-Fi: network joined */
    DWORD signal;             /* Wi-Fi: 0..100 */
    DWORD speed_mbps;         /* 0 if unknown */
} WEX_NET_CONNECTION;

/* The lists below are separated by spaces, an address with its prefix length ("192.168.1.5/24"). */
typedef struct
{
    DWORD duration;           /* seconds since the connection got its address, 0 if unknown */
    BOOL  dhcp;
    char  addresses[256];
    char  gateway[16];
    char  dns[256];
    char  wins[128];
    char  addresses6[512];
    char  dhcp_server[16];
    DWORD lease_obtained;     /* seconds since 1970, 0 if unknown */
    DWORD lease_expires;
} WEX_NET_DETAILS;

#define WEX_NET_IP_AUTO     0
#define WEX_NET_IP_MANUAL   1
#define WEX_NET_IP_DISABLED 2
#define WEX_NET_IP_OTHER    3   /* shared, link-local: shown, not changed */

typedef struct
{
    DWORD method;             /* WEX_NET_IP_* */
    DWORD method6;
    char  addresses[512];
    char  gateways[256];      /* "192.168.1.1/0": the metric follows the slash, 0 is automatic; the first is the usual one */
    char  dns[256];           /* empty: the servers of DHCP */
    char  search[256];        /* DNS suffixes to append */
    char  addresses6[512];
    char  gateway6[48];
    char  dns6[256];
} WEX_NET_IP;

#define WEX_NET_SET_IP4 0x01
#define WEX_NET_SET_IP6 0x02

#define WEX_NET_ACTION_DISABLE 0   /* a VPN: disconnect */
#define WEX_NET_ACTION_ENABLE  1   /* a VPN: connect */
#define WEX_NET_ACTION_RENEW   2   /* connect again, which asks for a new address */
#define WEX_NET_ACTION_LEAVE   3   /* Wi-Fi: leave the network, the adapter stays on */

/* why a connection could not be made (ERROR_CONNECTION_ABORTED, ERROR_TIMEOUT) */
#define WEX_NET_FAIL_OTHER     0
#define WEX_NET_FAIL_KEY       1   /* the key or password is wrong or missing */
#define WEX_NET_FAIL_ADDRESS   2   /* no address was given */
#define WEX_NET_FAIL_TIMEOUT   3   /* the network did not answer in time */
#define WEX_NET_FAIL_NOT_FOUND      4   /* the wireless network is out of range */
#define WEX_NET_FAIL_CABLE          5   /* no cable */
#define WEX_NET_FAIL_REASON_MASK    0x00ff
#define WEX_NET_FAIL_RESTORE_FAILED 0x0100   /* flag: the previous Wi-Fi key is not back after a failed join */
#define WEX_NET_FAIL_UNSURE         0x0200   /* flag, with WEX_NET_FAIL_KEY: it can also be a weak signal */

DWORD WINAPI WexNetList( WEX_NET_CONNECTION *list, DWORD max, DWORD *count );
DWORD WINAPI WexNetGetDetails( const char *key, WEX_NET_DETAILS *details );
DWORD WINAPI WexNetGetIp( const char *key, WEX_NET_IP *ip );
/* These wait for polkit's password dialog and for the result, with the owner window disabled. message (may be NULL) gets
 * NetworkManager's own words for a refusal. */
DWORD WINAPI WexNetSetIp( HWND owner, const char *key, const WEX_NET_IP *ip, DWORD which, char *message, DWORD message_size );
DWORD WINAPI WexNetAction( HWND owner, const char *key, DWORD action, DWORD *reason, char *message, DWORD message_size );
/* the name of a profile (WEX_NET_VPN, WEX_NET_BRIDGE) */
DWORD WINAPI WexNetRename( HWND owner, const char *key, const char *name, char *message, DWORD message_size );
/* Joins a wireless network and waits until it is connected. A saved profile for the SSID is activated (and updated when a
 * key is given); otherwise a new one is made, for all users, and a failed new one is not remembered. */
#define WEX_WIFI_JOIN_SAE    1   /* WPA3 */
#define WEX_WIFI_JOIN_HIDDEN 2   /* the network does not tell its name */
DWORD WINAPI WexNetJoinWifi( HWND owner, const char *ssid, const char *passphrase, DWORD flags, DWORD *reason,
                             char *message, DWORD message_size );
/* Empties the DNS cache of systemd-resolved; ERROR_NOT_SUPPORTED when it does not run, so that there is no cache. */
DWORD WINAPI WexDnsFlush( void );

/* the logged-in user: AccountsService */
typedef struct { char name[64]; char real_name[128]; char icon_file[260]; } WEX_USER;

DWORD WINAPI WexUserGet( WEX_USER *info );
/* The accounts for the logon screen, one per line: "name\treal name\ticon file\tlogged on (0/1)\tsession", the
 * session being the one LightDM saved for the account (may be empty). */
DWORD WINAPI WexUsersList( char *buffer, DWORD size, DWORD *needed );

/* One account as User Accounts (nusrmgr.cpl) shows it. name NULL: the caller's own. Creating and changing accounts goes
 * through netapi32 (docs/LOCAL_USERS_DESIGN.md); these are the parts it has no call for. */
typedef struct
{
    char   name[64], real_name[128], icon_file[260];   /* as in WEX_USER */
    DWORD  uid;
    BOOL   admin;        /* a computer administrator */
    BOOL   blank;        /* no password: it logs on at the logon screen only (docs/BLANK_PASSWORDS.md) */
    BOOL   logged_on;
    UINT64 logon_time;   /* the caller's own account: when this login session began, in microseconds since 1970 (UTC);
                          * 0 when logind does not say */
} WEX_ACCOUNT;

DWORD WINAPI WexAccountGet( const char *name, WEX_ACCOUNT *info );
/* The account's picture, a file by its Unix path (at most 1 MB, readable by the caller); it is copied. The own picture
 * (name NULL) needs no rights, another user's asks polkit for an administrator. */
DWORD WINAPI WexAccountSetPicture( HWND owner, const char *name, const char *unix_path );
/* Changes the caller's own password with the old one, through passwd(1), so that PAM's modules see both. new_password
 * NULL only checks old_password. ERROR_INVALID_PASSWORD: old_password is wrong; ERROR_PASSWORD_RESTRICTION: the new
 * one is refused, message (may be NULL) says why; ERROR_NOT_SUPPORTED: no passwd here; ERROR_GEN_FAILURE: passwd was
 * killed or stopped answering after both new passwords were sent, message says what to try. Clear the passwords afterwards. */
DWORD WINAPI WexPasswordChange( HWND owner, const char *old_password, const char *new_password, char *message, DWORD size );
/* The user's own password is about to be removed (an empty one set, which PAM does not see): what CryptProtectData protects with it
 * opens without a password from now on (docs/DPAPI_SECRETS.md 4.8.5). It changes no password. ERROR_SUCCESS: go on, also when nothing
 * is protected. ERROR_INVALID_PASSWORD: old_password does not open the data. Any other: it did not work, also not at a second try. After
 * an error nothing has changed, and the data stays closed when the password is removed all the same.
 * undo: the password was certainly not removed after all; never on a guess, or the data closes at the next logon without one.
 * It can take some seconds; the owner's messages are handled meanwhile. */
DWORD WINAPI WexPasswordProtectBlank( HWND owner, const char *old_password, BOOL undo );

/* The LightDM greeter protocol (logonui.exe).  WexGreeterRead returns one event as text; see dlls/wexhost/greeter.c. */
DWORD WINAPI WexGreeterConnect( void );
DWORD WINAPI WexGreeterAuthenticate( const char *user, DWORD *sequence );
DWORD WINAPI WexGreeterRespond( const char *secret );
DWORD WINAPI WexGreeterCancel( void );
DWORD WINAPI WexGreeterStartSession( const char *session );
DWORD WINAPI WexGreeterRead( char *buffer, DWORD size, DWORD timeout );

/* polkit authentication agent */
#define WEX_EVENT_STOP    0
#define WEX_EVENT_BEGIN   1
#define WEX_EVENT_CANCEL  2

typedef struct
{
    DWORD type;                          /* WEX_EVENT_* */
    char  cookie[WEX_COOKIE_MAX];
    char  action_id[WEX_COOKIE_MAX];
    char  message[WEX_TEXT_MAX];
    DWORD identity_count;
    char  identities[WEX_MAX_IDENTITIES][WEX_USER_MAX];   /* user names allowed to authenticate */
} WEX_AGENT_EVENT;

/* Called on a wexhost thread for every event; copy what you need and hand work to your UI thread. */
typedef void (CALLBACK *WEX_AGENT_CALLBACK)( const WEX_AGENT_EVENT *event, void *context );

DWORD WINAPI WexAgentStart( WEX_AGENT_CALLBACK callback, void *context );
/* Answer a WEX_EVENT_BEGIN: authenticate as user with password, or cancel.  Blocks for PAM (about a second). */
DWORD WINAPI WexAgentRespond( const char *cookie, const char *user, const char *password, BOOL cancel );
void  WINAPI WexAgentStop( void );

#define WEX_DISPLAY_MAX_MODES 128
typedef struct { DWORD width, height, refresh; } WEX_DISPLAY_MODE; /* refresh in millihertz */
typedef struct {
    char output[64];
    WEX_DISPLAY_MODE current;
    DWORD count;
    WEX_DISPLAY_MODE modes[WEX_DISPLAY_MAX_MODES];
} WEX_DISPLAY;
DWORD WINAPI WexDisplayGet(WEX_DISPLAY *display);
DWORD WINAPI WexDisplaySet(const WEX_DISPLAY_MODE *mode, BOOL persist);
/* Several outputs (X11): keeps the present modes and places of all of them for the next logon. */
DWORD WINAPI WexDisplaySaveLayout(void);

/* Linux windows: wexhost is the X11 window manager for every program that is not ours (native Linux programs,
 * Steam, Proton games).  The shell puts each of their windows into a Win32 window of its own (the "host"), so the
 * taskbar, Alt+Tab, the visual style and the z-order treat them like Windows programs.  See docs/LINUX_WINDOWS.md. */
#define WEX_WM_STOP       0
#define WEX_WM_MAP        1   /* a window wants to be shown: create its host and call WexWmManage */
#define WEX_WM_WITHDRAW   2   /* the program hid or destroyed it; it is released already: destroy the host */
#define WEX_WM_CONFIGURE  3   /* the program asks for another position or size (flags: WEX_WM_MOVE, WEX_WM_SIZE) */
#define WEX_WM_TITLE      4
#define WEX_WM_ICON       5
#define WEX_WM_STATE      6   /* states: WEX_WM_STATE_* to change, value: 0 remove, 1 add, 2 toggle */
#define WEX_WM_ACTIVATE   7   /* the program asks to be activated, or was clicked */
#define WEX_WM_MINIMIZE   8   /* the program asks to be minimized */
#define WEX_WM_KEY        9   /* a key of a shell combination (Windows key, Ctrl+Esc, Alt+Tab, Alt+F4) while a Linux
                               * window has the keyboard, to replay into Wine: value VK, flags WEX_WM_KEY_UP */
#define WEX_WM_HINTS     10   /* min_size or max_size changed */
#define WEX_WM_MOVERESIZE 11  /* the program's title bar or edge was dragged: value 0-7 edge (top-left clockwise to
                               * left, as _NET_WM_MOVERESIZE), 8 move; rect.left/top: pointer on the screen */
#define WEX_WM_DRAG      12   /* the pointer moved during it (rect.left/top), value 1 when the button is released */
#define WEX_WM_MENU      13   /* show the window menu at rect.left/top */
#define WEX_WM_OBSERVED  14   /* complete observed state, not a request; X11: only rect and serial, the answer to a
                               * _NET_WM_SYNC_REQUEST resize (the client has drawn at that size) */

#define WEX_WM_REFOCUS   15   /* X11, no window: the X window WexWmFocus chose last is gone and others appeared, as when Wine
                               * makes the X window of the foreground window again: call WexWmFocus for that one */
#define WEX_WM_COMPOSITION 16 /* X11, no window: composition ended by itself; value: the error, as WexCompositionSetEnabled has it */

#define WEX_WM_REHOSTED 17    /* X11: Wine made the frame's X window again and moved the program's window into the new one: place it */

#define WEX_WM_TYPE_NORMAL   0
#define WEX_WM_TYPE_DIALOG   1
#define WEX_WM_TYPE_UTILITY  2
#define WEX_WM_TYPE_SPLASH   3

#define WEX_WM_POSITION   0x01   /* MAP: the program chose the position (top-left of the frame, as X11 window managers do) */
#define WEX_WM_NO_BORDER  0x02   /* MAP: asked for no frame (Motif hints) */
#define WEX_WM_EXISTING   0x04   /* MAP: already on the screen when the window manager started */
#define WEX_WM_MOVE       0x08   /* CONFIGURE */
#define WEX_WM_SIZE       0x10   /* CONFIGURE */
#define WEX_WM_KEY_UP     0x20   /* KEY */
#define WEX_WM_OUTPUT     0x40   /* STATE, full screen: on the monitor at rect.left, rect.top (BINT-125) */

#define WEX_WM_STATE_FULLSCREEN  0x01
#define WEX_WM_STATE_MAXIMIZED   0x02
#define WEX_WM_STATE_MINIMIZED   0x04
#define WEX_WM_STATE_ABOVE       0x08
#define WEX_WM_STATE_FOCUSED     0x10

#define WEX_WM_BACKEND_AUTO     0
#define WEX_WM_BACKEND_X11      1
#define WEX_WM_BACKEND_WAYLAND  2
#define WEX_WM_CAP_X11_PARENT   0x01
#define WEX_WM_CAP_FOREIGN_FRAME 0x02
#define WEX_WM_CAP_NATIVE_ENV   0x04
#define WEX_WM_CAP_OBSERVE      0x08
/* X11: the backend sends _NET_WM_SYNC_REQUEST with each resize of a client that supports it, and reports the client's
 * answer as OBSERVED with rect and the configure serial (the server has SYNC and libXext loaded). */
#define WEX_WM_CAP_SYNC_SERIAL  0x10


/* WexCompositionSetEnabled, WEX_WM_COMPOSITION: composition works, but this computer draws too slowly for it */
#define ERROR_WEX_COMPOSITION_SLOW ERROR_NOT_CAPABLE

typedef struct
{
    char token[33];             /* native view lifetime token */
    char app_id[256];           /* UTF-8 desktop application identifier */
    char wayland_display[108];  /* compositor's normal socket */
    char xwayland_display[128]; /* empty when unavailable */
} WEX_NATIVE_WINDOW;
DWORD WINAPI WexWmGetNativeInfo( UINT64 window, WEX_NATIVE_WINDOW *info );

typedef struct
{
    DWORD  type;          /* WEX_WM_* */
    UINT64 window;        /* backend-local native window identifier */
    UINT64 owner;         /* MAP: the window it belongs to (WM_TRANSIENT_FOR), 0 if none */
    RECT   rect;          /* MAP, CONFIGURE: client area in screen coordinates */
    DWORD  window_type;   /* MAP: WEX_WM_TYPE_* */
    DWORD  flags;         /* WEX_WM_POSITION ... WEX_WM_SIZE */
    DWORD  states;        /* MAP: initial states; STATE: the states to change */
    DWORD  value;
    SIZE   min_size;      /* MAP, HINTS: client size limits, 0 when none */
    SIZE   max_size;
    DWORD  serial;        /* the configure this geometry answers, 0 when the client changed it; Wayland: the hosting
                           * group's serial; X11 (OBSERVED): the window's count of resizes sent with
                           * _NET_WM_SYNC_REQUEST, reported once the client has drawn at that size */
    DWORD  scale;         /* Wayland: the output scale of the logical geometry (120ths), 0 when the compositor does not say;
                           * always 0 on X11 */
} WEX_WM_EVENT;

/* Called on a wexhost thread for every event, like WEX_AGENT_CALLBACK. */
typedef void (CALLBACK *WEX_WM_CALLBACK)( const WEX_WM_EVENT *event, void *context );

/* desktop_window: the X window of the shell's virtual desktop, which is not managed.  ERROR_ALREADY_EXISTS: another
 * window manager runs on the display. */
DWORD WINAPI WexWmStart( UINT64 desktop_window, WEX_WM_CALLBACK callback, void *context );
/* AUTO selects X11 for an X desktop. Native Wayland adoption still requires
 * explicit selection until complete acceptance. Missing support returns ERROR_NOT_SUPPORTED. */
DWORD WINAPI WexWmStartEx( DWORD backend, UINT64 desktop_window, WEX_WM_CALLBACK callback, void *context );
DWORD WINAPI WexWmGetCapabilities( DWORD *backend, DWORD *capabilities );
/* As WexWmStartEx, for a shell that frames native windows in Win32 windows of its own. The callback runs on the calling
 * thread, which must handle sent messages (and calls WexWmStop), and the geometry of MAP and OBSERVED events (rect,
 * min_size, max_size) is in Wine pixels on every backend: Wayland's logical coordinates are mapped as the event is
 * delivered, against the frame WexWmSetHost names for the window (the taskbar's scale while it has none).
 * WEX_WM_HOSTED_UNTAGGED: the frames do not follow per-monitor DPI; an observation of a framed window comes without
 * its configure serial and scale (D6) and is mapped with the frame's scale. */
#define WEX_WM_HOSTED_UNTAGGED  0x01
DWORD WINAPI WexWmStartHosted( DWORD backend, UINT64 desktop_window, DWORD flags, WEX_WM_CALLBACK callback,
                               void *context );
/* The Win32 window that frames window from now on, NULL when the frame is gone. Call it on the WexWmStartHosted
 * thread, as soon as the frame exists (WM_NCCREATE). */
DWORD WINAPI WexWmSetHost( UINT64 window, HWND host );
/* The last MAP or OBSERVED geometry delivered for window, mapped again against its frame as it is now (after a DPI or
 * scale change). ERROR_NOT_FOUND: nothing was delivered for it. WexWmStartHosted thread only. */
DWORD WINAPI WexWmGetEvent( UINT64 window, WEX_WM_EVENT *event );
/* Backend-neutral host binding; platform window identifiers stay in wexhost.
 * Explicit Wayland backend: bind before ShowWindow (especially owned HWNDs).
 * ERROR_IO_PENDING means the request is installed; repeat on the owning UI
 * thread until success after the driver's group acknowledgement. Binding,
 * configure, release and stop belong to that UI thread. X11 behavior is unchanged.
 */
DWORD WINAPI WexWmBindHost( UINT64 window, HWND host, const RECT *client, const RECT *screen );
/* Put window into the host's X window (parent) at client (the host's client area, relative to parent) and show it;
 * screen is the same area on the screen.  parent 0 shows it unmanaged instead.  ERROR_INVALID_WINDOW_HANDLE: one of
 * the windows does not exist (yet). */
DWORD WINAPI WexWmManage( UINT64 window, UINT64 parent, const RECT *client, const RECT *screen );
DWORD WINAPI WexWmConfigure( UINT64 window, const RECT *client, const RECT *screen );
DWORD WINAPI WexWmSetState( UINT64 window, DWORD states );
DWORD WINAPI WexWmClose( UINT64 window );
/* Give the window back to the root window (its host goes away while the program keeps it). */
DWORD WINAPI WexWmRelease( UINT64 window, const RECT *screen );
DWORD WINAPI WexWmGetTitle( UINT64 window, WCHAR *title, DWORD count );
/* ARGB pixels, top-down, of the icon closest to size; ERROR_MORE_DATA when max pixels are not enough. */
/* The icon that a program gave a window: a Linux program's by its id, any other by hwnd (window 0). The smallest picture with at
 * least size pixels, else the largest: width x height pixels ARGB, straight alpha. A Linux program in a Wayland session may have
 * none and only name an icon, or have one as a program: width is 0 then and file its path (UTF-8, PNG). */
#define WEX_ICON_FILE_MAX 260
typedef struct { DWORD *pixels; DWORD max; DWORD width; DWORD height; char file[WEX_ICON_FILE_MAX]; } WEX_ICON;
DWORD WINAPI WexWmGetIcon( HWND hwnd, UINT64 window, DWORD size, WEX_ICON *icon );
/* Release every window to the root window and stop managing the display.
 * On a join timeout the handle is retained and GetLastError returns ERROR_TIMEOUT. */
void  WINAPI WexWmStop( void );
/* Synchronize X keyboard focus after switching a Win32 foreground window. */
DWORD WINAPI WexWmFocus( UINT64 window );
/* DWM effects of a Wayland window by the 32 hex digit shared handle of its wex_window_v1 (Wayland backend, compositor
 * protocol v13; ERROR_NOT_SUPPORTED otherwise). radius 0-32, backdrop WEX_WM_BACKDROP_*, flags WEX_WM_EFFECT_*,
 * tint 0xAARRGGBB, region (window coordinates) with WEX_WM_EFFECT_REGION. All zero clears the effects. */
#define WEX_WM_BACKDROP_NONE     0
#define WEX_WM_BACKDROP_BLUR     1
#define WEX_WM_BACKDROP_ACRYLIC  2
#define WEX_WM_BACKDROP_MICA     3
#define WEX_WM_BACKDROP_GRADIENT 4
#define WEX_WM_EFFECT_SHADOW     0x1
#define WEX_WM_EFFECT_DARK       0x2
#define WEX_WM_EFFECT_TINT       0x4
#define WEX_WM_EFFECT_REGION     0x8
#define WEX_WM_EFFECT_CLASS_SHADOW 0x10
/* WEX_WINDOW_EFFECT.shadow: a frame shadow (any nonzero value before: TRUE) or the shadow of a CS_DROPSHADOW class,
 * XP's look; the struct's layout is fixed (static asserts), so the style is the value, not a field */
#define WEX_SHADOW_FRAME 1
#define WEX_SHADOW_CLASS 2
/* Neutral DWM policy in Wine pixels, client coordinates and ABGR. The explicit
 * square sentinel is retained; materials FALSE skips X11 backdrop writes but
 * still clears the Wayland backdrop. This does not enable composition. */
enum wex_effect_kind
{
    WEX_EFFECT_NONE, WEX_EFFECT_BLUR, WEX_EFFECT_ACRYLIC, WEX_EFFECT_MICA, WEX_EFFECT_GRADIENT,
    /* Mica Alt (the tabbed backdrop) has its own tint, but travels as Mica with that tint explicit: this value is only
     * the key of its row in wex_material_default_tint and is never a WEX_WINDOW_EFFECT.kind */
    WEX_EFFECT_MICA_ALT
};
typedef struct
{
    DWORD kind, tint, radius, default_radius;
    RECT region;
    BOOL tinted, has_region, dark, shadow, materials;   /* shadow: 0, WEX_SHADOW_FRAME or WEX_SHADOW_CLASS */
    DWORD blend;   /* WEX_BLEND_PACK of wex_material_default_blend, or 0: no luminosity blend, the tint is drawn over */
} WEX_WINDOW_EFFECT;
#define WEX_BLEND_VALID 0x80000000
#define WEX_BLEND_PACK( y, l, a ) (WEX_BLEND_VALID | (DWORD)(y) | (DWORD)(l) << 8 | (DWORD)(a) << 16)
/* The materials' default tints (0xAABBGGRR, straight alpha), one table for both compositors: the shell sends them as
 * the tint, and the X11 composer and wexcomp draw what they are sent. As on Windows, blur behind and an accent gradient
 * without a colour have no tint of their own (FALSE). */
static inline BOOL wex_material_default_tint( DWORD kind, BOOL dark, DWORD *tint )
{
    switch (kind)
    {
    case WEX_EFFECT_MICA:    *tint = dark ? 0xcc202020 : 0x80f3f3f3; return TRUE;   /* 80 % / 50 % */
    case WEX_EFFECT_ACRYLIC: *tint = dark ? 0xb3202020 : 0xb3f3f3f3; return TRUE;   /* 70 % */
    /* Mica Alt: the colours are what Windows 11 draws over neutral (black, gray, white) wallpapers with transparency
     * effects on: light DADADA, dark 0A0A0A (docs/DWM_MEASUREMENTS.md, 2026-11-28; Mica's own F3F3F3 and 202020 are the
     * same measurement). The opacities are Mica's and PROVISIONAL: the neutral wallpapers gave the same value, which
     * says the real material is close to opaque there, so they may be raised. */
    case WEX_EFFECT_MICA_ALT: *tint = dark ? 0xcc0a0a0a : 0x80dadada; return TRUE;
    default: return FALSE;
    }
}
/* The materials' blend parameters (docs/MATERIAL_BLEND_NOTE.md, fitted to docs/DWM_MEASUREMENTS.md): the blurred backdrop B
 * becomes X = B + L * (SetLum(B, Y) - B) (a luminosity blend with a solid of lightness Y at opacity L), then
 * out = X + a * (SetLum(T, Lum(X)) - X) (a colour blend of the tint T at alpha a; for the neutral tints here that only
 * removes saturation). lum_y and lum_opacity are 0..255 (L = lum_opacity / 255), tint_alpha is a's 0..255. The tint colour
 * is the one of wex_material_default_tint. Used when the compositor knows the blend; otherwise the tint-over look above. */
struct wex_material_blend { BYTE lum_y, lum_opacity, tint_alpha; };
static inline BOOL wex_material_default_blend( DWORD kind, BOOL dark, struct wex_material_blend *blend )
{
    switch (kind)
    {
    case WEX_EFFECT_MICA:     blend->lum_y = dark ? 32 : 243;  blend->lum_opacity = 255; blend->tint_alpha = dark ? 0xcc : 0x80; return TRUE;
    case WEX_EFFECT_MICA_ALT: blend->lum_y = dark ? 10 : 218;  blend->lum_opacity = 255; blend->tint_alpha = dark ? 0 : 0x80; return TRUE;
    /* Acrylic: Y from the line out = (1 - L) B + L Y over neutrals (base 135 / 54, slope 0.36 so L = 0.64); the colour blend
     * is not seen in the fit (alpha about 0); an app's own tint (ACCENT_POLICY) is not this row */
    case WEX_EFFECT_ACRYLIC:  blend->lum_y = dark ? 84 : 211;  blend->lum_opacity = 163; blend->tint_alpha = 0; return TRUE;
    default: return FALSE;
    }
}
/* scale is zero for X11/missing identity, otherwise Wayland thousandths.
 * retry preserves X11's any-error and Wayland's NOT_READY-only retry policy. */
typedef struct { DWORD scale; BOOL retry; } WEX_WM_EFFECT_RESULT;
/* scale as in WEX_WM_EFFECT_RESULT: a new scale needs the effects again, like a new surface. */
typedef struct { DWORD backend; UINT64 window; char handle[33]; DWORD scale; } WEX_WM_IDENTITY;
DWORD WINAPI WexWmApplyEffects( HWND hwnd, const WEX_WINDOW_EFFECT *effect, WEX_WM_EFFECT_RESULT *result );
/* The same with the caller's sizeof(WEX_WINDOW_EFFECT) (at least the size without the blend field, 52): fields beyond it
 * are zero. Callers resolve it with GetProcAddress and use WexWmApplyEffects against a wexhost without it. */
DWORD WINAPI WexWmApplyEffectsEx( HWND hwnd, const WEX_WINDOW_EFFECT *effect, DWORD size, WEX_WM_EFFECT_RESULT *result );
DWORD WINAPI WexWmGetEffectIdentity( HWND hwnd, WEX_WM_IDENTITY *identity );
DWORD WINAPI WexWmSetClassShadow( HWND hwnd, BOOL shadow );   /* CS_DROPSHADOW, either backend; ERROR_NOT_READY: ask again */
/* PE-only HWND input; geometry stays in Wine pixels until host adaptation.
 * Calls are serialized by the shell bridge. NULL/0 forces a clear and invalidates
 * the success-only Wayland sent cache, including both per-window scales. */
typedef struct
{
    HWND dest, src;
    UINT32 flags, opacity;
    INT32 dest_rect[4], source_rect[4];
} WEX_WINDOW_THUMB;
DWORD WINAPI WexWmApplyThumbnails( const WEX_WINDOW_THUMB *records, DWORD count );
/* Keep this process's visible top-level windows, in enumeration order (8 X11,
 * 64 Wayland). Prefer the iconic picture window; fall back to a non-iconic
 * target as before. NULL target/picture ends Peek. No HWND crosses Unixlib. */
DWORD WINAPI WexWmPeekWindow( HWND target, HWND picture );
/* Selected backend clock. The caller keeps page mapped until a successful
 * detach; only the Wine-side wait thread pulses Win32 events. */
DWORD WINAPI WexWmSetClock( void *page, HANDLE event );
DWORD WINAPI WexWmWaitFrame( UINT64 *generation, DWORD timeout_ms );
/* A Wayland thumbnail record as the Unix side sends it (compositor protocol v14): dest and src are shared handles
 * (32 hex digits, no NUL), rectangles left, top, right, bottom in each window's coordinates; flags WEX_WM_THUMB_*. */
#define WEX_WM_THUMB_VISIBLE     0x1
#define WEX_WM_THUMB_HAS_SOURCE  0x4
typedef struct { char dest[32]; char src[32]; DWORD flags; DWORD opacity; INT dest_rect[4]; INT source_rect[4]; } WEX_WM_THUMB;

/* Optional X11 composition, off by default. Requires WexWmStart's connection.
 * Set returns ERROR_NOT_SUPPORTED for missing extensions, ERROR_ALREADY_EXISTS
 * when another compositor owns the selection or manual redirection. */
DWORD WINAPI WexCompositionSetEnabled( BOOL enabled );
DWORD WINAPI WexCompositionGetEnabled( BOOL *enabled );
DWORD WINAPI WexCompositionSetShadow( UINT64 xwindow, BOOL shadow );
/* radius 0-16, or square even where the default is round (a glass frame) */
#define WEX_CORNER_SQUARE  0x100
#define WEX_BACKDROP_NONE  0
#define WEX_BACKDROP_MICA  1
#define WEX_BACKDROP_BLUR  2       /* live blur of what is below (Aero glass, ACCENT_ENABLE_BLURBEHIND) */
#define WEX_BACKDROP_ACRYLIC 4     /* live blur and tint */
#define WEX_BACKDROP_GRADIENT 8    /* the tint alone (ACCENT_ENABLE_GRADIENT, _TRANSPARENTGRADIENT) */
#define WEX_BACKDROP_DARK  0x100   /* flag: dark tint */
#define WEX_BACKDROP_TINT  0x200   /* flag: tint is the color over the backdrop (0xAABBGGRR), not the default */
#define WEX_BACKDROP_REGION 0x400  /* flag: the blur covers region only (left, top, right, bottom; client area) */
#define WEX_BACKDROP_BLEND 0x800   /* flag: the luminosity and colour blend (WEX_BLEND_PACK in the property's seventh value) */
/* Live thumbnails (DWM P8): the whole list, replaced on each call. Rectangles are left, top, right, bottom;
 * dest relative to the destination window, source relative to the source window. */
#define WEX_THUMB_VISIBLE    0x1
#define WEX_THUMB_HAS_SOURCE 0x4
#define WEX_THUMB_MAX        80
struct compose_thumb { UINT64 dest_window; UINT64 src; UINT32 flags; UINT32 opacity; INT32 dest[4]; INT32 source[4]; };

/* Setup (setup.exe, oobe.exe): locale1 locale and keyboard layout; root's password; a new account through
 * AccountsService (account_type 1: administrator), with its password when one is given; session and automatic logon. */
DWORD WINAPI WexLocaleSet( const char *locale, const char *layout );
/* Apply an XKB layout immediately to the current X11 session via setxkbmap (no shell). */
DWORD WINAPI WexKeyboardSetNow( const char *model, const char *layout, const char *variant, const char *options );
DWORD WINAPI WexRootPasswordSet( const char *password );
/* begun: an earlier call began this account and did not finish it (ERROR_TIMEOUT: the reply came too late, and the account may
 * exist without a password). The call completes it, or makes it. With FALSE an account that exists is ERROR_USER_EXISTS. */
DWORD WINAPI WexUserCreate( const char *name, const char *real_name, int account_type, const char *password, BOOL begun );
DWORD WINAPI WexUserSetSession( const char *name, const char *session, BOOL autologin );

/* Visible freedesktop applications. UTF-8 rows: desktop ID, name, description,
 * categories, icon (for WexIconFile), separated by tabs and terminated by newline; final NUL.
 * ERROR_MORE_DATA returns the required byte count, including the final NUL. */
#define WEX_APP_ID_MAX 512
DWORD WINAPI WexAppsList( char *buffer, DWORD size, DWORD *needed );
/* The PNG file (a Unix path) of an icon by its name, for a picture of size x size: of the icon theme, SVG and XPM made into one. */
DWORD WINAPI WexIconFile( const char *icon, DWORD size, char *file, DWORD count );
/* Launch by desktop ID through GIO, without the shell's Wine environment. */
DWORD WINAPI WexAppsLaunch( const WCHAR *id );

/* The computer's hardware for Device Manager: a UTF-8 report of the devices (sysfs, the udev database) and their
 * kernel modules (libkmod), one item per line; the format is described in dlls/wexhost/hardware.c.
 * ERROR_MORE_DATA returns the required byte count, including the final NUL. */
DWORD WINAPI WexHardwareList( char *buffer, DWORD size, DWORD *needed );

/* Native notification area. Records contain UTF-8 strings and straight-alpha
 * ARGB pixels, with no process-local pointers in the Unix/WoW64 boundary. */
#define WEX_TRAY_PIXELS 4096
#define WEX_TRAY_MENU_MAX 128
#define WEX_TRAY_CHANGED 1
#define WEX_TRAY_REMOVED 2
#define WEX_TRAY_ACTIVATE 1
#define WEX_TRAY_SECONDARY 2
#define WEX_TRAY_CONTEXT 3
#define WEX_TRAY_SCROLL 4
#define WEX_TRAY_CLICK_MENU 5
#define WEX_TRAY_SCROLL_HORIZONTAL 6
#define WEX_TRAY_PASSIVE 1
#define WEX_TRAY_ATTENTION 2
#define WEX_TRAY_ITEM_MENU 4
typedef struct
{
    DWORD event, token, flags, width, height;
    char id[256], title[256], tooltip[512];
    DWORD pixels[WEX_TRAY_PIXELS];
} WEX_TRAY_ITEM;
typedef struct
{
    INT id, parent;
    DWORD enabled, visible, separator, toggle, checked;
    char label[256];
} WEX_TRAY_MENU_ENTRY;
typedef struct
{
    DWORD count;
    WEX_TRAY_MENU_ENTRY entries[WEX_TRAY_MENU_MAX];
} WEX_TRAY_MENU;
typedef void (CALLBACK *WEX_TRAY_CALLBACK)(const WEX_TRAY_ITEM *, void *);
DWORD WINAPI WexTrayStart(WEX_TRAY_CALLBACK callback, void *context);
DWORD WINAPI WexTrayStop(void);
/* x/y use native screen coordinates (compositor logical pixels on Wayland).
 * CLICK_MENU instead carries the event timestamp in x and the menu id in value. */
DWORD WINAPI WexTrayAction(DWORD token, DWORD action, INT x, INT y, INT value);
DWORD WINAPI WexTrayGetMenu(DWORD token, INT root, WEX_TRAY_MENU *menu);

/* Read lease on the image of an elevated program (the elevation broker, docs/ELEVATION_CONSENT_WORKORDER.md Part A).
 * WexLeaseTake takes a Linux read lease on the open file and starts watching it; *lease is 0 if none is needed (the
 * user cannot write the file anyway). ERROR_NOT_SUPPORTED: the image filesystem is unvalidated or cannot be
 * identified, including when no lease is needed. ERROR_SHARING_VIOLATION: someone has the file open for writing;
 * ERROR_FILE_SYSTEM_LIMITATION: no lease can be taken (no lease support, or a file the user can write but does not
 * own). When a writer opens the file the lease breaks: the process given to WexLeaseArm is ended, the lease is
 * given up and 'event' is set. WexLeaseArm( lease, 0 ) says a launch starts (the lease is kept until the process is
 * known), WexLeaseArm( lease, pid ) names the process; both return ERROR_FILE_CORRUPT if the lease has broken
 * already (the caller then ends the process itself). WexLeaseRelease stops the watching and gives the lease up. */
DWORD WINAPI WexLeaseTake(HANDLE file, HANDLE event, UINT64 *lease);
DWORD WINAPI WexLeaseArm(UINT64 lease, DWORD pid);
DWORD WINAPI WexLeaseRelease(UINT64 lease, BOOL *broken);

/* Private E1-S6 metadata-only interface. Production builds return NOT_SUPPORTED.
 * Operations and bounded byte encodings: e1s6_protocol.h, docs/E1_S6_TRANSPORT.md. */
DWORD WINAPI WexE1s6Transport(HANDLE pipe, DWORD operation, void *buffer, DWORD size, UINT64 *channel);

/* Ask the elevation broker to start image elevated (docs/ELEVATION_CALLERS_WORKORDER.md, E1). Same arguments and
 * errors as wexelevate_run() in wexelevate.h. Stock shell32 and msi call it while elevation is enforced. */
DWORD WINAPI WexElevateRun(const WCHAR *image, const WCHAR *cmdline, const WCHAR *cwd, const WCHAR *env,
                           DWORD env_len, DWORD show, DWORD flags, HANDLE *process, DWORD *pid);

/* OOBE Optional Components Coordinator */
DWORD WINAPI WexOobeGetComponents( char *buffer, DWORD size, DWORD *needed );
DWORD WINAPI WexOobeGetTerms( const char *verb, char *sha256, DWORD sha256_size, char *buffer, DWORD size, DWORD *needed );
DWORD WINAPI WexOobeInstall( const char *verb, const char *sha256, char *err_buf, DWORD err_size );
DWORD WINAPI WexOobeGetReceipts( char *buffer, DWORD size, DWORD *needed );

/* Review-only embedded terms (CoreFonts). These never install anything:
 * Info reports payload size/cache state, Start begins a bounded cancellable
 * download, Query is read-mostly and safe to retry, Cancel stops it. */
DWORD WINAPI WexOobeReviewInfo( const char *verb, ULONG64 *total, DWORD *packages, BOOL *cached );
DWORD WINAPI WexOobeReviewStart( const char *verb, char *op_id, DWORD op_id_size, char *err_buf, DWORD err_size );
DWORD WINAPI WexOobeReviewQuery( const char *op_id, char *status, DWORD status_size, ULONG64 *done,
                                 ULONG64 *total, char *fingerprint, DWORD fingerprint_size,
                                 char *err_buf, DWORD err_size );
DWORD WINAPI WexOobeReviewCancel( const char *op_id, char *err_buf, DWORD err_size );

/* Sound: the session's sound server (PipeWire or PulseAudio) through libpulse. ERROR_NOT_SUPPORTED: no library or no
 * server. A call takes a few milliseconds; a server that hangs is given up after three seconds. */
#define WEX_AUDIO_PLAYBACK  0   /* playback devices */
#define WEX_AUDIO_RECORDING 1   /* recording devices */
#define WEX_AUDIO_STREAM    2   /* what the programs play (their own streams) */
/* With one of the first two, for WexAudioList: also the sockets of the sound cards that are not in use and have something
 * plugged in, such as HDMI beside the speakers. These have no volume. WexAudioSetDefault turns the card to such a one;
 * it then has another name and index. */
#define WEX_AUDIO_OTHER_PORTS 0x100

#define WEX_AUDIO_LINE_OTHER      0
#define WEX_AUDIO_LINE_MICROPHONE 1
#define WEX_AUDIO_LINE_LINEIN     2

typedef struct
{
    DWORD index;              /* names it in the calls below, as long as it exists */
    DWORD volume;             /* 0..100, of the louder channel */
    INT   balance;            /* -100 (left only) .. 100 (right only) */
    DWORD left, right;        /* 0..100, what volume and balance make */
    BOOL  can_balance;        /* FALSE: mono */
    BOOL  mute;
    BOOL  is_default;         /* devices: programs use this one unless they choose another */
    BOOL  playing;            /* streams: not paused */
    DWORD line;               /* recording devices: WEX_AUDIO_LINE_* */
    char  name[256];          /* the server's name of the device, the same after a restart */
    char  description[256];   /* for the user, UTF-8; streams: the program */
} WEX_AUDIO_ITEM;

#define WEX_AUDIO_DEFAULT      0xffffffff   /* index: the default device; WEX_AUDIO_STREAM: all of them */
#define WEX_AUDIO_KEEP_BALANCE 0x7fffffff

/* Up to max items; *count gets how many there are (ERROR_MORE_DATA when that is more than max). A computer without
 * sound devices has none. */
DWORD WINAPI WexAudioList( DWORD kind, WEX_AUDIO_ITEM *items, DWORD max, DWORD *count );
/* ERROR_NOT_FOUND: there is no such device or stream (any more), or no stream at all for WEX_AUDIO_DEFAULT. */
DWORD WINAPI WexAudioSetVolume( DWORD kind, DWORD index, DWORD volume, INT balance );
DWORD WINAPI WexAudioSetMute( DWORD kind, DWORD index, BOOL mute );
/* Default playback or recording device, kept by the sound server for the next session. */
DWORD WINAPI WexAudioSetDefault( DWORD kind, DWORD index );

/* Power schemes: since when nobody used mouse or keyboard, in milliseconds and over all programs, and whether
 * WexMonitorTimeoutSet works here. X11 only (ERROR_NOT_SUPPORTED in a Wayland session). */
DWORD WINAPI WexIdleGet( DWORD *idle, BOOL *monitor_off );
/* The monitor turns off after this many seconds without input (at most 65535); 0: never. Lasts for the session. */
DWORD WINAPI WexMonitorTimeoutSet( DWORD seconds );

typedef struct
{
    BOOL session_active;      /* this login session is the one on the screen */
    BOOL sleep_blocked;       /* a program asked that the computer does not go to sleep by itself (logind inhibitor) */
    BOOL has_lid;
    char power_key[32];       /* logind's settings: "poweroff", "suspend", "hibernate", "ignore", ... */
    char lid_switch[32];
    char profile[32];         /* the processor's power profile, empty without power-profiles-daemon */
} WEX_POWER_INFO;

/* logind, UPower and power-profiles-daemon. ERROR_NOT_SUPPORTED: no logind. */
DWORD WINAPI WexPowerInfoGet( WEX_POWER_INFO *info );
/* "power-saver", "balanced" or "performance" (a processor without that one gets "balanced") */
DWORD WINAPI WexPowerProfileSet( const char *profile );
/* hold: the computer waits with going to sleep (logind gives five seconds) until this is called with FALSE, so that the
 * session can be locked first. *pending (may be NULL): TRUE from WEX_HOST_CHANGE_SLEEP before the sleep to the one after. */
DWORD WINAPI WexSleepDelay( BOOL hold, BOOL *pending );

/* What Windows programs asked for with SetThreadExecutionState and PowerSetRequest, for the caller's session */
typedef struct
{
    DWORD state;           /* ES_SYSTEM_REQUIRED, ES_DISPLAY_REQUIRED, ES_AWAYMODE_REQUIRED: held now */
    DWORD display_count;   /* these count the calls that only start the idle time again */
    DWORD system_count;
} WEX_EXECUTION_STATE;

/* *event (event may be NULL) is set after a change, an auto-reset event; one waiter per session. The caller closes it. */
DWORD WINAPI WexExecutionStateGet( WEX_EXECUTION_STATE *state, HANDLE *event );
/* While held the computer does not go to sleep by itself, whoever's session is on the screen (logind's "idle" lock); Stand by
 * and the lid work as before. The end of the process gives it back. */
DWORD WINAPI WexIdleInhibit( BOOL hold );
/* The idle time starts again, as if somebody had used the mouse. X11 only. */
DWORD WINAPI WexIdleReset( void );
/* While held the monitor stays on; afterwards it has its full time again. X11 only. */
DWORD WINAPI WexMonitorHold( BOOL hold );

#ifdef __cplusplus
}
#endif

#endif
