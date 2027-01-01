/*
 * WineExplorer host services - PE/Unix interface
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

#ifndef __WEXHOST_UNIX_H
#define __WEXHOST_UNIX_H

#include <stdarg.h>

#include <windef.h>
#include <winternl.h>

#include "wine/unixlib.h"
#include "wexhost.h"

/* Every call returns STATUS_SUCCESS; the Win32 outcome (0, ERROR_ACCESS_DENIED, ...) is in params->err. */

struct init_params { DWORD err; };
struct host_watch_params { DWORD changes, err; };
C_ASSERT( sizeof(struct host_watch_params) == 8 );
C_ASSERT( FIELD_OFFSET(struct host_watch_params, err) == 4 );

struct timedate_get_params { WEX_TIMEDATE info; DWORD err; };

struct timedate_set_time_params { INT64 unix_usec; BOOL relative; DWORD err; };

struct timedate_set_tz_params { char timezone[WEX_TZ_NAME_MAX]; DWORD err; };

struct timedate_set_ntp_params { BOOL enable; DWORD err; };

struct timedate_list_tz_params { ULONG64 buffer; DWORD size; DWORD needed; DWORD err; };

struct agent_start_params { DWORD err; };

struct agent_next_event_params { WEX_AGENT_EVENT event; DWORD err; };

struct agent_respond_params
{
    char cookie[WEX_COOKIE_MAX];
    char user[WEX_USER_MAX];
    char password[WEX_PASSWORD_UTF8_MAX];
    BOOL cancel;
    DWORD err;
};

struct agent_stop_params { DWORD err; };

struct power_can_params { DWORD action; DWORD result; DWORD err; };
struct power_do_params { DWORD action; DWORD err; };
struct battery_get_params { WEX_BATTERY info; DWORD err; };
struct hostname_get_params { WEX_HOSTNAME info; DWORD err; };
struct release_get_params { WEX_RELEASE info; DWORD err; };
C_ASSERT( sizeof(WEX_RELEASE) == 368 && FIELD_OFFSET(WEX_RELEASE, version) == 32 && FIELD_OFFSET(WEX_RELEASE, stage) == 64 &&
          FIELD_OFFSET(WEX_RELEASE, build) == 96 && FIELD_OFFSET(WEX_RELEASE, package) == 112 && FIELD_OFFSET(WEX_RELEASE, text) == 208 );
extern NTSTATUS release_get( void *args );
/* B216: which of the linked sessions (their servers' pids and accounts' uids) is seat0's active logind session (its
 * index, or ~0) */
#define WEX_CONSOLE_MAX_SESSIONS 256
struct console_session_params { DWORD pids[WEX_CONSOLE_MAX_SESSIONS]; DWORD uids[WEX_CONSOLE_MAX_SESSIONS]; DWORD count;
                                DWORD index; DWORD err; };
struct hostname_set_params { char name[128]; BOOL pretty; DWORD err; };
struct boot_get_params { WEX_BOOT info; DWORD err; };
struct boot_set_params { DWORD menu_timeout; BOOL recovery_enabled; DWORD recovery_timeout; BOOL auto_restart;
                         char message[512]; DWORD err; };
struct boot_set_options_params { char text[WEX_BOOT_OPTIONS_MAX]; DWORD generation; char message[512]; DWORD err; };
struct timesync_get_params { char servers[WEX_TIMESYNC_SERVERS_MAX + 64]; DWORD err; };
struct timesync_set_params { char servers[WEX_TIMESYNC_SERVERS_MAX + 64]; DWORD err; };
struct timesync_now_params { DWORD err; };
struct files_run_params { ULONG64 sources; ULONG64 target; char verb[16]; DWORD replace; DWORD err; char message[512]; };
struct appsvc_start_params { DWORD err; };
struct update_status_params { WEX_UPDATE_STATUS status; DWORD err; };
struct update_settings_params { DWORD mode, day, hour; char message[512]; DWORD err; };
struct update_action_params { DWORD value, err; };
struct user_get_params { WEX_USER info; DWORD err; };

struct net_get_status_params { WEX_NET_STATUS status; DWORD err; };
struct net_wifi_state_params { DWORD state; DWORD err; };
struct net_scan_wifi_params { ULONG64 buffer; DWORD max; DWORD count; DWORD err; };
struct net_disconnect_params { DWORD err; };
struct net_enable_params { DWORD err; };
/* Network Connections (netshell.dll, wzcdlg.dll) */
struct net_list_params { ULONG64 buffer; DWORD max; DWORD count; DWORD err; };
struct net_get_details_params { char key[64]; WEX_NET_DETAILS details; DWORD err; };
struct net_get_ip_params { char key[64]; WEX_NET_IP ip; DWORD err; };
struct net_set_ip_params { char key[64]; WEX_NET_IP ip; DWORD which; char message[512]; DWORD err; };
struct net_action_params { char key[64]; DWORD action; DWORD reason; char message[512]; DWORD err; };
struct net_rename_params { char key[64]; char name[128]; char message[512]; DWORD err; };
struct net_join_wifi_params { char ssid[64]; char passphrase[128]; DWORD flags; DWORD reason; char message[512]; DWORD err; };
struct dns_flush_params { DWORD err; };
struct display_get_params { WEX_DISPLAY display; DWORD err; };
struct display_set_params { WEX_DISPLAY_MODE mode; BOOL persist; DWORD err; };
extern NTSTATUS display_get(void *args);
extern NTSTATUS display_set(void *args);
struct display_save_layout_params { DWORD err; };
extern NTSTATUS display_save_layout(void *args);
/* shellkeys.c: the shell's key combinations while a Linux program has the keyboard, for both window manager
 * backends. SHELL_MOD_* are the X11 and wlroots modifier masks (and wex_window_manager_v1's shell_key_modifiers). */
#define SHELL_MOD_SHIFT 0x01
#define SHELL_MOD_CTRL  0x04
#define SHELL_MOD_ALT   0x08
#define SHELL_MOD_ANY   0xffffffffu   /* the key with any modifiers */
struct shell_key_grab { unsigned int keysym, modifiers; };
extern const struct shell_key_grab shell_key_grabs[];
extern const unsigned int shell_key_grab_count;
struct shell_key_backend
{
    void (*push)(const WEX_WM_EVENT *event);   /* queue an event for the shell */
    BOOL (*hold)(BOOL hold);                   /* keep (or stop keeping) every key until the replay ends */
};
struct shell_replay
{
    BOOL active, alt_tab;
    unsigned int key;     /* the key that started it */
    WORD held[3];         /* modifiers pressed in Wine */
    unsigned int held_count;
};
extern WORD shell_key_vk(unsigned int keysym);
extern void shell_key_event(struct shell_replay *replay, const struct shell_key_backend *backend, unsigned int keysym,
                            unsigned int key, unsigned int modifiers, BOOL up);
extern void shell_key_end(struct shell_replay *replay, const struct shell_key_backend *backend);

/* wloutput.c: TRUE in a Wayland session whose compositor manages outputs (*err is then the answer) */
extern BOOL wl_outputs_get(WEX_DISPLAY *display, DWORD *err);
extern BOOL wl_outputs_set(const WEX_DISPLAY_MODE *mode, DWORD *err);

struct apps_list_params { ULONG64 buffer; DWORD size; DWORD needed; DWORD err; };
struct icon_file_params { char icon[512]; DWORD size; char file[WEX_ICON_FILE_MAX]; DWORD err; };
struct apps_launch_params { char id[WEX_APP_ID_MAX]; DWORD err; };
extern NTSTATUS apps_list(void *args);
extern NTSTATUS apps_launch(void *args);
extern NTSTATUS icon_file(void *args);

struct hw_list_params { ULONG64 buffer; DWORD size; DWORD needed; DWORD err; };
extern NTSTATUS hw_list(void *args);

struct users_list_params { ULONG64 buffer; DWORD size; DWORD needed; DWORD err; };
struct locale_set_params { char locale[64]; char layout[64]; DWORD err; };
struct keyboard_set_now_params { char model[32]; char layout[64]; char variant[64]; char options[64]; DWORD err; };
struct root_pass_set_params { char password[WEX_PASSWORD_UTF8_MAX]; DWORD err; };
struct user_create_params { char name[64]; char real_name[128]; int account_type; BOOL begun; char password[WEX_PASSWORD_UTF8_MAX]; DWORD err; };
struct user_set_session_params { char name[64]; char session[64]; BOOL autologin; DWORD err; };
struct greeter_params { char text[512]; DWORD value; DWORD err; };
struct greeter_read_params { ULONG64 buffer; DWORD size; DWORD timeout; DWORD err; };
extern NTSTATUS greeter_connect(void *args);
extern NTSTATUS greeter_authenticate(void *args);
extern NTSTATUS greeter_respond(void *args);
extern NTSTATUS greeter_cancel(void *args);
extern NTSTATUS greeter_start_session(void *args);
extern NTSTATUS greeter_read(void *args);

struct wm_start_params { UINT64 desktop; DWORD err; };
struct wm_next_event_params { WEX_WM_EVENT event; DWORD err; };
struct wm_manage_params { UINT64 window; UINT64 parent; RECT client; RECT screen; DWORD err; };
struct wm_window_params { UINT64 window; RECT client; RECT screen; DWORD value; DWORD err; };
struct wm_get_title_params { UINT64 window; char title[1024]; DWORD err; };
/* the window by its id or, in a Wayland session, by the shared handle of a Wine window; without pixels (width 0) maybe the file
 * of the program's icon */
struct wm_get_icon_params { UINT64 window; char handle[33]; DWORD size; ULONG64 pixels; DWORD max; DWORD width; DWORD height;
                            char file[WEX_ICON_FILE_MAX]; DWORD err; };
struct wm_stop_params { DWORD err; };
struct wm_start_ex_params { UINT64 desktop; DWORD backend; DWORD err; };
struct wm_capabilities_params { DWORD backend; DWORD capabilities; DWORD err; };
/* The registry value by which Wine's Wayland driver finds the shell's socket: value is its name, data the runtime directory,
 * the ordinary socket and the shell's own, each with its terminating zero; err ERROR_NOT_SUPPORTED without one */
struct wm_shell_socket_params { char value[32]; char data[332]; DWORD size; DWORD err; };
struct wm_native_info_params { UINT64 window; WEX_NATIVE_WINDOW info; DWORD err; };
struct wm_binding_params { UINT64 window; char token[33], controller[33]; DWORD err; };
/* The output a logical point is on, from the Wayland driver (WEX_WAYLAND_OUTPUT_ORIGINS_SYMBOL); err ERROR_NOT_SUPPORTED without it */
struct wm_output_origins_params { INT x, y, logical_x, logical_y, physical_x, physical_y; DWORD err; };
/* DWM effects of a Wayland window by its shared handle (wex_window_manager_v1.set_effects, protocol v13) */
struct wm_effects_params { char handle[33]; DWORD radius, backdrop, flags, tint; INT region[4]; DWORD blend, err; };
/* New neutral effects call. Identity is resolved on the PE side, XID first as
 * in the original bridge. No HWNDs or native pointers cross this transport.
 * Wayland region is already offset to window coordinates, still in Wine pixels. */
struct wm_apply_effects_params
{
    UINT64 window;
    DWORD backend, scale;
    char handle[36];
    WEX_WINDOW_EFFECT effect;
    DWORD err, reserved;
};
C_ASSERT( sizeof(WEX_WINDOW_EFFECT) == 56 );
C_ASSERT( FIELD_OFFSET(WEX_WINDOW_EFFECT, region) == 16 );
C_ASSERT( FIELD_OFFSET(WEX_WINDOW_EFFECT, materials) == 48 );
C_ASSERT( FIELD_OFFSET(WEX_WINDOW_EFFECT, blend) == 52 );
C_ASSERT( sizeof(struct wm_apply_effects_params) == 120 );
C_ASSERT( FIELD_OFFSET(struct wm_apply_effects_params, backend) == 8 );
C_ASSERT( FIELD_OFFSET(struct wm_apply_effects_params, handle) == 16 );
C_ASSERT( FIELD_OFFSET(struct wm_apply_effects_params, effect) == 52 );
C_ASSERT( FIELD_OFFSET(struct wm_apply_effects_params, err) == 108 );
extern NTSTATUS wm_apply_effects(void *args);
extern INT wm_effect_coord(INT value, DWORD scale, int rounding);
/* Legacy Wayland records remain at their original offsets. The appended X11
 * pointer slots are zero-extended PE addresses, borrowed only for the synchronous
 * call, exactly like composition_thumbs/peek. backend X11 selects those slots;
 * zero retains the legacy Wayland record/handle contract. */
struct wm_thumbnails_params
{
    DWORD count;
    BYTE records[80 * 104];
    DWORD err;
    UINT64 x11_thumbs;
    DWORD backend, reserved;
};
C_ASSERT( FIELD_OFFSET(struct wm_thumbnails_params, x11_thumbs) == 8328 );
C_ASSERT( FIELD_OFFSET(struct wm_thumbnails_params, records) == 4 );
C_ASSERT( FIELD_OFFSET(struct wm_thumbnails_params, err) == 8324 );
C_ASSERT( sizeof(struct compose_thumb) == 56 );
C_ASSERT( FIELD_OFFSET(struct wm_thumbnails_params, backend) == 8336 );
C_ASSERT( sizeof(struct wm_thumbnails_params) == 8344 );
extern NTSTATUS wm_thumbnails(void *args);
struct wm_peek_params
{
    char target[33];
    DWORD count;
    char keep[64][32];
    DWORD err, padding;
    UINT64 x11_target, x11_keep;
    DWORD backend, reserved;
};
C_ASSERT( FIELD_OFFSET(struct wm_peek_params, x11_target) == 2096 );
C_ASSERT( FIELD_OFFSET(struct wm_peek_params, count) == 36 );
C_ASSERT( FIELD_OFFSET(struct wm_peek_params, keep) == 40 );
C_ASSERT( FIELD_OFFSET(struct wm_peek_params, x11_keep) == 2104 );
C_ASSERT( FIELD_OFFSET(struct wm_peek_params, backend) == 2112 );
C_ASSERT( sizeof(struct wm_peek_params) == 2120 );
extern NTSTATUS wm_peek(void *args);
/* Explicit X11 compatibility routing for the legacy Composition exports; the
 * original handle-based wm_thumbnails/wm_peek calls still use the selected WM. */
extern NTSTATUS wm_backend_thumbnails(void *args);
extern NTSTATUS wm_backend_peek(void *args);
struct wm_clock_params { UINT64 page, event; DWORD err, reserved; };
struct wm_clock_wait_params { UINT64 generation; DWORD timeout_ms, err; };
C_ASSERT( FIELD_OFFSET(struct wm_clock_params, event) == 8 );
C_ASSERT( FIELD_OFFSET(struct wm_clock_params, err) == 16 );
C_ASSERT( sizeof(struct wm_clock_params) == 24 );
C_ASSERT( FIELD_OFFSET(struct wm_clock_wait_params, timeout_ms) == 8 );
C_ASSERT( FIELD_OFFSET(struct wm_clock_wait_params, err) == 12 );
C_ASSERT( sizeof(struct wm_clock_wait_params) == 16 );
extern NTSTATUS wm_clock(void *args);
extern NTSTATUS wm_clock_wait(void *args);
/* the Wayland frame clock: the shared page is filled on every frame event of the compositor (DwmFlush) */
extern DWORD wayland_wm_set_clock(void *page);
extern BOOL wayland_wm_composition(void);
struct dwm_clock_page;
/* the frame clock (clock.c): a composed frame, the end of a clock, a wake, and the wait of the shell's thread */
extern void wex_clock_tick(struct dwm_clock_page *page, INT64 qpc);
extern void wex_clock_stop(struct dwm_clock_page *page);
extern void wex_clock_wake(void);
extern INT64 wex_clock_qpc(INT64 monotonic_ns);
extern NTSTATUS wm_binding(void *args);
extern NTSTATUS wm_output_origins(void *args);
extern NTSTATUS wm_shell_socket(void *args);
extern NTSTATUS wm_native_info(void *args);
extern NTSTATUS wm_start_ex(void *args);
extern NTSTATUS wm_capabilities(void *args);
extern NTSTATUS wm_next_event(void *args);
extern NTSTATUS wm_manage(void *args);
extern NTSTATUS wm_configure(void *args);
extern NTSTATUS wm_set_state(void *args);
extern NTSTATUS wm_close(void *args);
extern NTSTATUS wm_release(void *args);
extern NTSTATUS wm_get_title(void *args);
extern NTSTATUS wm_get_icon(void *args);
extern BOOL wex_icon_file( const char *icon, const char *app_id, int icon_size, char *path, size_t size );   /* apps.c */
extern BOOL wex_find_icon( const char *icon, int icon_size, char *path, size_t size );                  /* icons.c */
extern BOOL wex_find_png_icon( const char *icon, int icon_size, char *path, size_t size );
extern BOOL wex_decode_icon( const char *path, int size, DWORD *pixels, DWORD *width, DWORD *height );
extern NTSTATUS wm_stop(void *args);
extern NTSTATUS wm_focus(void *args);

#ifdef WINE_UNIX_LIB
struct wm_backend_ops
{
    DWORD backend, capabilities;
    unixlib_entry_t start, next_event, manage, configure, set_state, close;
    unixlib_entry_t release, get_title, get_icon, stop, focus;
    unixlib_entry_t native_info;
    unixlib_entry_t binding, get_capabilities;
    unixlib_entry_t effects, thumbnails, peek;   /* NULL: not supported by the backend */
    unixlib_entry_t apply_effects;              /* neutral policy, distinct from legacy handle effects */
    unixlib_entry_t clock;
};
extern const struct wm_backend_ops x11_wm_backend;
extern const struct wm_backend_ops wayland_wm_backend;
extern BOOL wayland_wm_native_environment(char wayland[108], char xdisplay[128]);
#endif

struct composition_params { BOOL enabled; DWORD err; DWORD slow_ms; /* a frame that takes longer is slow, 0: none is */ };
extern NTSTATUS composition_set(void *args);
extern NTSTATUS composition_get(void *args);
struct composition_shadow_params { UINT64 window; BOOL shadow; DWORD err; };
extern NTSTATUS composition_shadow(void *args);
struct composition_corner_params { UINT64 window; DWORD radius; DWORD err; };
extern NTSTATUS composition_corner(void *args);
struct composition_backdrop_params { UINT64 window; DWORD backdrop; DWORD tint; INT region[4]; DWORD blend; DWORD err; };
extern NTSTATUS composition_backdrop(void *args);
struct composition_thumbs_params { UINT64 thumbs; DWORD count; DWORD err; };
extern NTSTATUS composition_thumbs(void *args);
struct composition_peek_params { UINT64 target; UINT64 keep; DWORD count; DWORD err; };
extern NTSTATUS composition_peek(void *args);
struct composition_clock_wait_params { UINT64 generation; DWORD timeout_ms; };
extern NTSTATUS composition_clock_wait(void *args);
/* x11wm calls these with x_mutex held; Display/XEvent stay on the Unix side. */
extern DWORD compose_set(void *display, unsigned long root, unsigned long desktop, int *x_error, BOOL enabled, DWORD slow_ms);
extern DWORD compose_ended(void);   /* the error when composition ended by itself since the last call */
extern BOOL compose_enabled(void);
extern DWORD compose_shadow(unsigned long window, BOOL shadow);
extern void compose_active(unsigned long window);
extern DWORD compose_corner(unsigned long window, unsigned int radius);
extern DWORD compose_backdrop(unsigned long window, unsigned int backdrop, unsigned int tint, const INT *region,
                              unsigned int blend);
extern DWORD compose_thumbnails(const struct compose_thumb *thumbs, unsigned int count);
extern DWORD compose_peek(unsigned long target, const UINT64 *keep, unsigned int count);
extern DWORD compose_clock(void *page, HANDLE event);
extern void compose_event(void *event);
extern void compose_paint(void);
extern long compose_event_mask(unsigned long window, long wm_mask);

struct tray_params { WEX_TRAY_ITEM item; DWORD err; };
struct tray_action_params { DWORD token, action; INT x, y, value; DWORD err; };
struct tray_menu_params { DWORD token; INT root; WEX_TRAY_MENU menu; DWORD err; };
extern NTSTATUS tray_start(void *args);
extern NTSTATUS tray_next(void *args);
extern NTSTATUS tray_stop(void *args);
extern NTSTATUS tray_wake(void *args);
extern NTSTATUS tray_action(void *args);
extern NTSTATUS tray_menu(void *args);

struct lease_take_params { UINT64 file; UINT64 lease; DWORD err; };
struct lease_monitor_params { UINT64 lease; DWORD broken; DWORD err; };
struct lease_arm_params { UINT64 lease; DWORD pid; DWORD err; };
struct lease_release_params { UINT64 lease; DWORD broken; DWORD err; };
extern NTSTATUS lease_take(void *args);
extern NTSTATUS lease_monitor(void *args);
extern NTSTATUS lease_stop(void *args);
extern NTSTATUS lease_arm(void *args);
extern NTSTATUS lease_release(void *args);
#ifdef WINE_UNIX_LIB
extern void tray_x11_next(WEX_TRAY_ITEM *item);
extern int tray_x11_fd(void);
extern BOOL tray_x11_pending(void);
extern BOOL tray_x11_action(struct tray_action_params *params);
extern void tray_x11_stop(void);
#endif

struct oobe_components_params { ULONG64 buffer; DWORD size; DWORD needed; DWORD err; };
struct oobe_terms_params { char verb[32]; char sha256[65]; ULONG64 buffer; DWORD size; DWORD needed; DWORD err; };
struct oobe_install_params { char verb[32]; char sha256[65]; char err_buf[256]; DWORD err; };
struct oobe_receipts_params { ULONG64 buffer; DWORD size; DWORD needed; DWORD err; };

/* Review-only embedded terms. Bounded op-id (coordinator ids are at most
 * "review_" + 31-byte verb + "_" + 32 hex = 73 chars), typed numeric fields,
 * and a fixed fingerprint slot. QUERY/CANCEL are read-mostly: retrying them
 * can never resubmit a start or an install. */
struct oobe_review_info_params { char verb[32]; ULONG64 total; DWORD packages; BOOL cached; DWORD err; };
struct oobe_review_start_params { char verb[32]; char op_id[96]; char err_buf[256]; DWORD err; };
struct oobe_review_query_params { char op_id[96]; char status[16]; ULONG64 done; ULONG64 total; char fingerprint[65]; char err_buf[256]; DWORD err; };
struct oobe_review_cancel_params { char op_id[96]; char err_buf[256]; DWORD err; };

/* the calls, in order, from wexhost_unix_funcs.h (the Unix side builds its tables from the same list) */
#define WEXHOST_UNIX_FUNC( e, f ) e,
enum wexhost_funcs
{
#include "wexhost_unix_funcs.h"
    unix_funcs_count
};
#undef WEXHOST_UNIX_FUNC

struct e1s6_transport_params
{
    UINT64 pipe, channel, buffer;
    DWORD operation, size, err, reserved;
};
C_ASSERT( sizeof(struct e1s6_transport_params) == 40 );
C_ASSERT( FIELD_OFFSET(struct e1s6_transport_params, operation) == 24 );
extern NTSTATUS e1s6_transport(void *args);

/* The verifier host's CLOCK_MONOTONIC in nanoseconds. now is nonzero and err
 * is ERROR_SUCCESS on success; on clock failure or overflow err is an error
 * and now is 0. */
struct monotonic_ns_params
{
    UINT64 now;
    DWORD err;
};
C_ASSERT( sizeof(struct monotonic_ns_params) == 16 );
C_ASSERT( FIELD_OFFSET(struct monotonic_ns_params, err) == 8 );
extern NTSTATUS monotonic_ns(void *args);

/* audio.c: Volume Control and the default sound devices */
#define WEX_AUDIO_SET_VOLUME  0   /* value 0..100, balance */
#define WEX_AUDIO_SET_MUTE    1
#define WEX_AUDIO_SET_DEFAULT 2
struct audio_list_params { UINT64 items; DWORD kind, max, count, err; };
struct audio_set_params { DWORD kind, index, what, value; INT balance; DWORD err; };
extern NTSTATUS audio_list(void *args);
extern NTSTATUS audio_set(void *args);
extern NTSTATUS audio_watch_next(void *args);   /* struct host_watch_params */
extern NTSTATUS audio_watch_stop(void *args);   /* struct init_params */

/* idle.c and unixlib.c: power schemes */
struct idle_get_params { DWORD idle; BOOL monitor_off; DWORD err; };
struct monitor_timeout_params { DWORD seconds, err; };
struct power_info_get_params { WEX_POWER_INFO info; DWORD err; };
struct power_profile_set_params { char profile[32]; DWORD err; };
struct sleep_delay_params { BOOL hold, pending; DWORD err; };
struct power_hold_params { BOOL hold; DWORD err; };   /* idle_inhibit, monitor_hold; idle_reset (without hold) */
struct execution_state_params { BOOL open_event; DWORD state, display_count, system_count, event, err; };
extern NTSTATUS idle_get(void *args);
extern NTSTATUS idle_reset(void *args);
extern NTSTATUS monitor_timeout_set(void *args);
extern NTSTATUS monitor_hold(void *args);
extern NTSTATUS execution_state_get(void *args);
/* polkit's authentication agent (unixlib.c): the helper that checks a password (password.c) */
extern int polkit_authorize( const char *user, const char *cookie, const char *password );

/* User Accounts and Change Password */
struct account_get_params { char name[64]; WEX_ACCOUNT info; DWORD err; };   /* an empty name: the caller's account */
C_ASSERT( FIELD_OFFSET(WEX_ACCOUNT, logon_time) == 472 );
C_ASSERT( sizeof(WEX_ACCOUNT) == 480 );
C_ASSERT( FIELD_OFFSET(struct account_get_params, err) == 544 );
struct account_set_picture_params { char name[64]; char path[1024]; DWORD err; };
struct password_change_params
{
    char old_password[WEX_PASSWORD_UTF8_MAX], new_password[WEX_PASSWORD_UTF8_MAX], message[256];
    BOOL check_only;
    DWORD err;
};
extern NTSTATUS password_change(void *args);
struct password_protected_accounts_params
{
    char sids[1024];   /* one on a line */
    DWORD err;
};
extern NTSTATUS password_protected_accounts(void *args);
struct password_protect_blank_params
{
    char sid[80], password[WEX_PASSWORD_UTF8_MAX];
    BOOL undo;
    DWORD err;
};
extern NTSTATUS password_protect_blank(void *args);

#define WEXHOST_CALL( func, params ) WINE_UNIX_CALL( unix_ ## func, params )

#endif
