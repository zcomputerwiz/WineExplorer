/*
 * The active power scheme at work: when the monitor turns off, when the computer goes to sleep, how fast the
 * processor runs, and the lock before a standby
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/* The monitor is the X server's work (DPMS), which only gets the time. For standby and hibernation the shell looks at the
 * server's idle time every half minute and asks logind. The settings are powercfg.cpl's (wexpowercfg.h).
 * Windows programs that keep the monitor or the computer awake (SetThreadExecutionState, PowerSetRequest) are the
 * wineserver's knowledge, which sets an event at every change. The services of an installed computer run under another
 * wineserver: src/programs/wexpower holds logind's lock for them, as this file does for the programs of the session. */

#include <stdlib.h>
#include <windows.h>
#include <wexhost.h>
#include <wexpowercfg.h>

#include "wine/debug.h"
#include "powerpolicy.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define LOOK_INTERVAL 30000   /* ms */
#define START_DELAY    3000   /* the logon does not wait for the services asked here */
#define REQUESTS_PAUSE 1000   /* some programs ask again with every picture that they draw */

static HWND timer_window;
static UINT_PTR timer, requests_timer;
static UINT requests_message;
static HANDLE requests_event, requests_wait;
static WEX_EXECUTION_STATE requests;
static BOOL idle_held;        /* logind keeps the computer awake for us */
static BOOL started;          /* applied for the first time */
static BOOL on_battery;
static DWORD monitor_time;    /* seconds, 0: never */
static DWORD sleep_time;      /* seconds, 0: never */
static DWORD sleep_action;    /* WEX_POWER_SUSPEND or WEX_POWER_HIBERNATE */
static BOOL monitor_held;     /* a film runs: the monitor stays on */
static BOOL lock_on_sleep;
static LONGLONG awake_since;  /* nobody can have been idle for longer than since then; ms */
static LONGLONG last_look;

/* by the clock on the wall, which goes on while the computer sleeps */
static LONGLONG now_ms(void)
{
    ULARGE_INTEGER time;
    FILETIME ft;

    GetSystemTimeAsFileTime(&ft);
    time.LowPart = ft.dwLowDateTime;
    time.HighPart = ft.dwHighDateTime;
    return time.QuadPart / 10000;
}

static BOOL can_do(DWORD action)
{
    DWORD can = WEX_POWER_NO;

    /* not with a password question: nobody is there to answer it */
    return !WexPowerCan(action, &can) && can == WEX_POWER_YES;
}

static BOOL sound_plays(void)
{
    static WEX_AUDIO_ITEM streams[32];   /* one thread */
    DWORD count = 0, i, err = WexAudioList(WEX_AUDIO_STREAM, streams, ARRAY_SIZE(streams), &count);

    if (err && err != ERROR_MORE_DATA) return FALSE;
    count = min(count, ARRAY_SIZE(streams));
    for (i = 0; i < count; i++) if (streams[i].playing && !streams[i].mute) return TRUE;
    return FALSE;
}

/* the window in front, when it is not the shell's own, covers its whole monitor */
static BOOL program_full_screen(void)
{
    HWND hwnd = GetForegroundWindow();
    MONITORINFO info = { sizeof(info) };
    DWORD pid = 0;
    RECT rect;

    if (!hwnd || !IsWindowVisible(hwnd) || !GetWindowRect(hwnd, &rect)) return FALSE;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return FALSE;
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info)) return FALSE;
    return rect.left <= info.rcMonitor.left && rect.top <= info.rcMonitor.top &&
           rect.right >= info.rcMonitor.right && rect.bottom >= info.rcMonitor.bottom;
}

/* Linux programs that play a film suspend the X server's screen saver and DPMS themselves. Windows programs ask for the
 * monitor; a full-screen program with sound counts too, since not every old one asks. */
static void hold_monitor(void)
{
    BOOL hold = (requests.state & ES_DISPLAY_REQUIRED) || (program_full_screen() && sound_plays());

    if (hold == monitor_held) return;
    if (!WexMonitorHold(hold)) monitor_held = hold;
}

static void read_requests(void)
{
    WEX_EXECUTION_STATE now;
    BOOL hold;

    if (WexExecutionStateGet(&now, NULL)) return;
    if (now.display_count != requests.display_count) WexIdleReset();
    if (now.system_count != requests.system_count) awake_since = now_ms();
    requests = now;
    hold = !!(now.state & (ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED | ES_AWAYMODE_REQUIRED));
    if (hold != idle_held && !WexIdleInhibit(hold)) idle_held = hold;
}

static void look_for_sleep(void)
{
    LONGLONG now = now_ms(), limit = (LONGLONG)sleep_time * 1000;
    WEX_POWER_INFO info;
    DWORD idle, err;

    /* the computer slept in between (the X server does not count that time), or the clock was set */
    if (last_look && (now < last_look || now - last_look > 4 * LOOK_INTERVAL)) awake_since = now;
    last_look = now;
    if (!sleep_time || WexIdleGet(&idle, NULL) || idle < LOOK_INTERVAL) return;

    /* A program that kept the computer awake leaves it the full time afterwards. So logind is asked at every look while nobody
     * uses the computer, not only at the end of the time: a service may have asked once in the middle (wexpower). */
    if ((requests.state & (ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED | ES_AWAYMODE_REQUIRED)) ||
        WexPowerInfoGet(&info) || info.sleep_blocked)
    {
        awake_since = now;
        return;
    }
    if (idle < limit || now - awake_since < limit) return;

    /* From here the time starts again whatever the answer: a sleep that fails is not tried every half minute. */
    awake_since = now;
    /* another user's session is on the screen (Switch User): that one decides */
    if (sound_plays() || !info.session_active) return;
    if (!can_do(sleep_action)) return;
    if ((err = WexPowerDo(NULL, sleep_action))) WARN("no standby, error %lu\n", err);
}

static const char *profile_name(UCHAR throttle)
{
    switch (throttle)
    {
    case PO_THROTTLE_NONE:     return "performance";
    case PO_THROTTLE_ADAPTIVE: return "balanced";
    default:                   return "power-saver";
    }
}

void powerpolicy_apply(void)
{
    static struct wex_power_scheme schemes[WEX_POWER_SCHEMES_MAX];   /* one thread, too large for its stack */
    const struct wex_power_scheme *scheme = schemes;
    GLOBAL_USER_POWER_POLICY global;
    UINT count, active, i;
    DWORD standby, hibernate;

    started = TRUE;
    if (!(count = wex_power_read_schemes(schemes, ARRAY_SIZE(schemes)))) return;
    active = wex_power_get_active();
    for (i = 0; i < count; i++) if (schemes[i].id == active) scheme = &schemes[i];

    monitor_time = on_battery ? scheme->policy.VideoTimeoutDc : scheme->policy.VideoTimeoutAc;
    standby = on_battery ? scheme->policy.IdleTimeoutDc : scheme->policy.IdleTimeoutAc;
    hibernate = on_battery ? scheme->hibernate_dc : scheme->hibernate_ac;
    if (standby && !can_do(WEX_POWER_SUSPEND)) standby = 0;
    if (hibernate && !can_do(WEX_POWER_HIBERNATE)) hibernate = 0;
    /* whichever comes first; a computer in standby does not wake up to hibernate */
    sleep_action = hibernate && (!standby || hibernate < standby) ? WEX_POWER_HIBERNATE : WEX_POWER_SUSPEND;
    sleep_time = sleep_action == WEX_POWER_HIBERNATE ? hibernate : standby;
    awake_since = now_ms();
    WexMonitorTimeoutSet(monitor_time);
    WexPowerProfileSet(profile_name(on_battery ? scheme->policy.ThrottlePolicyDc : scheme->policy.ThrottlePolicyAc));

    wex_power_read_global(&global, FALSE);
    lock_on_sleep = (global.GlobalFlags & EnablePasswordLogon) && can_do(WEX_POWER_LOCK);
    powerpolicy_sleep_changed();

    TRACE("scheme %s: monitor %lu s, %s %lu s, lock %d\n", debugstr_w(scheme->name), monitor_time,
          sleep_action == WEX_POWER_HIBERNATE ? "hibernate" : "standby", sleep_time, lock_on_sleep);
    SetTimer(timer_window, timer, LOOK_INTERVAL, NULL);   /* without a time too: a lock that logind refused is tried again */
}

void powerpolicy_set_source(BOOL battery)
{
    if (battery == on_battery) return;
    on_battery = battery;
    if (started) powerpolicy_apply();
}

/* logind says when the computer goes to sleep, however that was asked for, and when it is back. It waits for our
 * inhibitor, so the greeter is on the screen before the sleep and not a moment after waking up. */
void powerpolicy_sleep_changed(void)
{
    static BOOL busy, asleep;
    WEX_POWER_INFO info;
    BOOL pending;
    DWORD err;

    if (busy || !started) return;   /* WexPowerDo handles messages; the loop looks again */
    busy = TRUE;
    for (;;)
    {
        WexSleepDelay(lock_on_sleep && !asleep, &pending);
        if (pending == asleep) break;
        asleep = pending;
        if (!asleep) awake_since = now_ms();
        /* another user's session on the screen is not ours to lock */
        else if (lock_on_sleep && !WexPowerInfoGet(&info) && info.session_active &&
                 (err = WexPowerDo(NULL, WEX_POWER_LOCK))) WARN("no lock before the standby, error %lu\n", err);
    }
    busy = FALSE;
}

static void CALLBACK requests_callback(void *arg, BOOLEAN timeout)
{
    PostMessageW(timer_window, requests_message, 0, 0);
}

static void wait_for_requests(void)
{
    if (requests_wait) UnregisterWait(requests_wait);
    requests_wait = NULL;
    if (requests_event &&
        !RegisterWaitForSingleObject(&requests_wait, requests_event, requests_callback, NULL, INFINITE, WT_EXECUTEONLYONCE))
        requests_wait = NULL;
}

/* The event stays set for changes in the pause, so nothing is lost. */
void powerpolicy_requests_changed(void)
{
    if (!started) return;
    read_requests();
    hold_monitor();
    SetTimer(timer_window, requests_timer, REQUESTS_PAUSE, NULL);
}

void powerpolicy_timer(UINT_PTR id)
{
    static BOOL busy;

    if (id == requests_timer)
    {
        KillTimer(timer_window, requests_timer);
        wait_for_requests();
        return;
    }
    if (busy) return;   /* WexPowerDo handles messages */
    busy = TRUE;
    if (!started)
    {
        powerpolicy_apply();
        if (!WexExecutionStateGet(&requests, &requests_event)) powerpolicy_requests_changed();
    }
    else
    {
        read_requests();
        hold_monitor();
        look_for_sleep();
    }
    busy = FALSE;
}

void powerpolicy_start(HWND hwnd, UINT_PTR timer_id, UINT_PTR requests_timer_id, UINT requests_msg)
{
    timer_window = hwnd;
    timer = timer_id;
    requests_timer = requests_timer_id;
    requests_message = requests_msg;
    SetTimer(hwnd, timer_id, START_DELAY, NULL);
}

void powerpolicy_stop(void)
{
    KillTimer(timer_window, timer);
    KillTimer(timer_window, requests_timer);
    if (requests_wait) UnregisterWaitEx(requests_wait, INVALID_HANDLE_VALUE);
    if (requests_event) CloseHandle(requests_event);
    requests_wait = requests_event = NULL;
    if (monitor_held) WexMonitorHold(FALSE);
    if (idle_held) WexIdleInhibit(FALSE);
    monitor_held = idle_held = FALSE;
    if (started) WexSleepDelay(FALSE, NULL);
    started = FALSE;
    last_look = 0;
}
