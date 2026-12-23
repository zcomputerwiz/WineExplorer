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
 * server's idle time every half minute and asks logind. The settings are powercfg.cpl's (wexpowercfg.h). */

#include <stdlib.h>
#include <windows.h>
#include <wexhost.h>
#include <wexpowercfg.h>

#include "wine/debug.h"
#include "powerpolicy.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define LOOK_INTERVAL 30000   /* ms */
#define START_DELAY    3000   /* the logon does not wait for the services asked here */

static HWND timer_window;
static UINT_PTR timer;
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

/* ES_DISPLAY_REQUIRED and ES_SYSTEM_REQUIRED when a Windows program asked for them (SetThreadExecutionState) */
static ULONG execution_state(void)
{
    ULONG state = 0;

    if (CallNtPowerInformation(SystemExecutionState, NULL, 0, &state, sizeof(state))) return 0;
    return state;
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

/* Linux programs that play a film suspend the X server's screen saver and DPMS themselves. Windows programs call
 * SetThreadExecutionState, which Wine does not carry out; a full-screen program with sound stands for it. */
static void hold_monitor(void)
{
    BOOL hold = (execution_state() & ES_DISPLAY_REQUIRED) || (program_full_screen() && sound_plays());

    if (hold == monitor_held) return;
    monitor_held = hold;
    WexMonitorTimeoutSet(hold ? 0 : monitor_time);
}

static void look_for_sleep(void)
{
    LONGLONG now = now_ms(), limit = (LONGLONG)sleep_time * 1000;
    WEX_POWER_INFO info;
    DWORD idle, err;

    /* the computer slept in between (the X server does not count that time), or the clock was set */
    if (last_look && (now < last_look || now - last_look > 4 * LOOK_INTERVAL)) awake_since = now;
    last_look = now;
    if (!sleep_time || WexIdleGet(&idle, NULL) || idle < limit || now - awake_since < limit) return;

    /* From here the time starts again whatever the answer: as on Windows a program that kept the computer awake leaves
     * it the full time afterwards, and a sleep that fails is not tried every half minute. */
    awake_since = now;
    if ((execution_state() & (ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED)) || sound_plays()) return;
    /* another user's session is on the screen (Switch User): that one decides */
    if (WexPowerInfoGet(&info) || !info.session_active || info.sleep_blocked) return;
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
    monitor_held = FALSE;
    WexMonitorTimeoutSet(monitor_time);
    WexPowerProfileSet(profile_name(on_battery ? scheme->policy.ThrottlePolicyDc : scheme->policy.ThrottlePolicyAc));

    wex_power_read_global(&global, FALSE);
    lock_on_sleep = (global.GlobalFlags & EnablePasswordLogon) && can_do(WEX_POWER_LOCK);
    powerpolicy_sleep_changed();

    TRACE("scheme %s: monitor %lu s, %s %lu s, lock %d\n", debugstr_w(scheme->name), monitor_time,
          sleep_action == WEX_POWER_HIBERNATE ? "hibernate" : "standby", sleep_time, lock_on_sleep);
    if (monitor_time || sleep_time) SetTimer(timer_window, timer, LOOK_INTERVAL, NULL);
    else KillTimer(timer_window, timer);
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

void powerpolicy_timer(void)
{
    static BOOL busy;

    if (busy) return;   /* WexPowerDo handles messages */
    busy = TRUE;
    if (!started) powerpolicy_apply();
    else
    {
        if (monitor_time) hold_monitor();
        look_for_sleep();
    }
    busy = FALSE;
}

void powerpolicy_start(HWND hwnd, UINT_PTR timer_id)
{
    timer_window = hwnd;
    timer = timer_id;
    SetTimer(hwnd, timer_id, START_DELAY, NULL);
}

void powerpolicy_stop(void)
{
    KillTimer(timer_window, timer);
    if (started) WexSleepDelay(FALSE, NULL);
    started = FALSE;
    last_look = 0;
}
