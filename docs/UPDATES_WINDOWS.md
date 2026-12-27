<!-- SPDX-License-Identifier: GPL-2.0-or-later
     Copyright 2026 WineExplorer contributors -->
# Updates windows and the `org.wineexplorer.Update1` D-Bus interface

Status: stage U3 client contract (2026-12-25). `wex-update.service` (stage U2) does not exist yet; this document defines the exact system-bus interface that `src/dlls/wexhost`, `src/dlls/wuaucpl.cpl`, `src/dlls/sysdm.cpl`, `src/programs/wupdmgr`, and `src/dlls/stobject/updatetray.c` speak. Whoever implements `wex-update.service` implements this interface.

## 1. Bus identity

| Item | Value |
|---|---|
| Bus | System bus (`DBUS_BUS_SYSTEM`) |
| Bus name | `org.wineexplorer.Update1` |
| Object path | `/org/wineexplorer/Update1` |
| Interface | `org.wineexplorer.Update1` |
| Polkit action (settings) | `org.wineexplorer.update1.configure` (`auth_admin_keep`, matching `Boot1` and `TimeSync1`) |

No method accepts a package name, a file path, a URL, an APT flag, or a command string. All work runs inside `wex-update.service` using the fixed configuration from stage U1.

## 2. Methods

| Method | In signature | Out signature | Caller rights | Description |
|---|---|---|---|---|
| `Status` | *(none)* | `a{sv}` | Any local user, any session | Returns the full current snapshot (keys below). Must return quickly without waiting on APT or the network. |
| `Check` | *(none)* | *(none)* | Active local session | Starts an asynchronous check for updates. Waits up to 10 seconds for APT's lock; if still held, sets `error_code = "apt_locked"`. Progress and completion arrive via `Changed`. |
| `Download` | *(none)* | *(none)* | Active local session | Starts downloading the currently available due updates. Returns immediately once accepted. Progress and completion arrive via `Changed`. |
| `InstallAtRestart` | `s action` | *(none)* | Active local session | Asks the index once more, prepares the ready update for the offline boot, and answers **when that is done** (up to 405 s), without rebooting. `Failed` when the update is no longer offered or cannot be prepared (`error_code` says why), `Cancelled` when `Cancel` came meanwhile; `Status` answers all the time. `action` must be `"restart"` or `"off"`; any other value raises `InvalidArgs`. The window then calls msgina's `power_mgmt_execute_action` with `POWER_ACTION_RESTART`, **for `"off"` as well**, so programs can save or refuse: the update is installed in a start of its own, which turns the computer off at its end. If the restart is refused or cancelled, the update remains staged for the next restart and the window tells the user. |
| `Cancel` | *(none)* | *(none)* | Active local session | Cancels an in-progress check or download, or takes back a pending `InstallAtRestart` staging. Safe to call when idle (no-op). |
| `SetSettings` | `u mode, u day, u hour, b interactive` | *(none)* | Active local session; administrator via polkit (`org.wineexplorer.update1.configure`) | Changes the Automatic Updates policy. Arguments are validated before polkit is asked (`InvalidArgs`). Calling with unchanged `(mode, day, hour)` is a no-op and emits no `Changed` signal. |

### Argument values for `SetSettings`

| Argument | Valid values |
|---|---|
| `mode` | `0` = Off, `1` = Notify only, `2` = Download and let me choose, `3` = Automatic at day and hour |
| `day` | `0` = Every day, `1` = Sunday, `2` = Monday, `3` = Tuesday, `4` = Wednesday, `5` = Thursday, `6` = Friday, `7` = Saturday |
| `hour` | `0`..`23` (local time hour) |
| `interactive` | `true` to allow polkit to show an authentication prompt; `false` to fail immediately with `NotAuthorized` when authorization is not already held |

## 3. `Status()` dictionary keys

All keys are optional for forward compatibility, but a compliant service returns all of them. Unknown keys are ignored by clients.

| Key | D-Bus type | Meaning |
|---|---|---|
| `mode` | `u` | Current Automatic Updates mode (`0`..`3`, same encoding as `SetSettings`). |
| `day` | `u` | Scheduled day (`0` = every day, `1`..`7` = Sunday..Saturday). |
| `hour` | `u` | Scheduled hour (`0`..`23`). |
| `can_configure` | `b` | `true` when polkit answers `yes`, or `challenge` for a member of the administrators group; `false` for everyone else. When `false`, clients display the open elevation shield (`IDI_SHIELD`) and lock the controls. |
| `last_check` | `x` | Unix UTC timestamp (seconds) of the last completed check, or `0` if never checked. |
| `state` | `s` | Current state: `"idle"`, `"checking"`, `"no_updates"`, `"available"`, `"downloading"`, `"ready"`, `"waiting_restart"`, `"error"`. |
| `has_updates` | `b` | `true` when one or more updates are available, downloading, ready, or waiting for restart. |
| `index_stale` | `b` | `true` when no new signed index has been received for more than 14 days (section 6 of `docs/UPDATES_DESIGN.md`). |
| `restart_required` | `b` | `true` when updates are staged or scheduled for the next restart or shut down. |
| `ready_to_install` | `b` | `true` when downloads are complete and verified, ready for `InstallAtRestart`. |
| `install_mode` | `s` | `""` (not scheduled), `"restart"`, or `"off"`. |
| `can_cancel` | `b` | `true` when `Cancel` can stop the current check/download or unschedule a pending `InstallAtRestart`. |
| `progress_percent` | `u` | Download progress `0`..`100`. |
| `downloaded_bytes` | `t` | Bytes downloaded so far in the current transfer. |
| `total_bytes` | `t` | Total bytes for the current download or available update set. |
| `current_item` | `s` | Short display name of the item currently being downloaded (empty when not downloading). |
| `error_code` | `s` | Stable machine-readable code for the last error (empty when none); see section 5. |
| `error_detail` | `s` | Optional short diagnostic text (no secrets, no stack traces). |
| `updates` | `a(ssstsss)` | Available/pending items: `(name, current_version, new_version, size_bytes, summary, notes, item_state)`. `summary` is one line of plain text (at most 200 characters). `notes` is longer plain text (at most 8 KB), never HTML. `item_state` is `"due"`, `"downloading"`, `"ready"`, `"later"`, `"held-back"`, or `"failed"`. |
| `history` | `a(xssss)` | Recent history entries, newest first: `(timestamp_unix_s, name, version, action, result)` where `action` is `"install"`, `"rollback"`, or `"check"`, and `result` is `"ok"`, `"failed"`, or `"cancelled"`. The service stores history outside rollback state (at most 200 entries, with each failed or rolled-back update as its own entry); windows display the newest 32. |

Clients cap `updates` and `history` at 32 entries each (`WEX_UPDATE_MAX_ITEMS`, `WEX_UPDATE_MAX_HISTORY`).

## 4. Signals

| Signal | Arguments | Meaning |
|---|---|---|
| `Changed` | *(none)* | State, settings, progress, updates, error, or history changed. Clients treat this as an invalidation hint and call `Status()` again on a worker thread. |

Clients also watch `org.freedesktop.DBus.NameOwnerChanged` for `arg0='org.wineexplorer.Update1'`. Only an owner that **appears** is news. The service ends after a minute without work and is started by the next call, so an owner that vanishes means nothing: the windows and the shield keep what it said last. If they asked `Status()` then, that call would start the service again, for ever (`change_message()` in `src/dlls/wexhost/unixlib.c`; test: `scripts/updates-idle-check.sh`). After a crash systemd starts the service again (`Restart=on-failure`), and its new owner makes them read the state.

For download progress, the service should emit `Changed` at a modest rate (at most a few times per second, plus on state transitions).

## 5. Errors

All errors follow the `scripts/wexrootsvc.py` convention mapped by `src/dlls/wexhost/unixlib.c`:

| D-Bus error name | Win32 code in `wexhost` | When used |
|---|---|---|
| `org.wineexplorer.Update1.Error.NotAuthorized` | `ERROR_ACCESS_DENIED` | Polkit refused or caller is not allowed. |
| `org.wineexplorer.Update1.Error.Cancelled` | `ERROR_CANCELLED` | User dismissed the polkit password dialog. |
| `org.wineexplorer.Update1.Error.InvalidArgs` | `ERROR_INVALID_PARAMETER` | Invalid `mode`/`day`/`hour` or `InstallAtRestart` action. |
| `org.wineexplorer.Update1.Error.Busy` | `ERROR_GEN_FAILURE` | Operation cannot start because another one is active. |
| `org.wineexplorer.Update1.Error.Failed` | `ERROR_GEN_FAILURE` | Any other service failure; message is returned in `SetSettings`'s detail buffer when applicable. |
| `org.freedesktop.DBus.Error.ServiceUnknown` / `NameHasNoOwner` / `Disconnected` | `ERROR_NOT_SUPPORTED` | `wex-update.service` is absent or stopped. |
| `org.freedesktop.DBus.Error.NoReply` / `Timeout` | `ERROR_TIMEOUT` | Call exceeded the client timeout. |

### `error_code` values in `Status()`

Clients map every `error_code` via `src/include/wexupdate_text.h` to a plain sentence explaining what happened and what the user can do:

| `error_code` | User action explained |
|---|---|
| `no_network` | Check the network connection and try again. |
| `expired_index` | Update information is out of date; check the system clock and network, then check again. |
| `bad_signature` | Signature verification failed and nothing was installed; try again later or report the issue if it continues. |
| `hash_mismatch` | A downloaded file did not match the signed update list and was discarded; check again to retry. |
| `disk_full` | Free up disk space (at least twice the update size) and try again. |
| `low_battery` | Connect the computer to AC power or charge the battery above 30 percent, then try again. |
| `held_back` | A required system package is not available yet; check again later. |
| `apt_locked` | Another program is installing software. Try again in a few minutes. (`Check` waits up to 10 seconds for APT's lock before reporting this code.) |
| `debian_mirror` | The system package mirror did not answer; update checks for WineExplorer still worked, try again later. |
| `not_authorized` | Administrator rights are required for this action. |
| `cancelled` | The last operation was cancelled. |
| `service_busy` | Another update operation is already in progress; wait for it to finish. |
| `update_changed` | The update is no longer offered, or another version is; check for updates again. |
| `taken_back` | The last update was removed and the version before is installed again; `error_detail` is the version that was removed. The shield says it once to each user (`LastTakenBack` beside `LastBalloonDay`). |
| `internal` | An unexpected error occurred in the update service; try again later. |

## 6. Timeout and UI blocking policy

- `Status`, `Check`, `Download`, and `Cancel` use a **3000 ms** D-Bus timeout in `wexhost`.
- `InstallAtRestart` uses **480000 ms**: its answer comes when everything is prepared, and the window restarts the computer then.
- `SetSettings` uses a **120000 ms** timeout (polkit prompt) and runs via `run_pumped` on a helper thread so the owner window remains painted while inert.
- All UI callers (`wuaucpl.cpl`, `sysdm.cpl`, `wupdmgr.exe`, `stobject/updatetray.c`) invoke `WexUpdateStatus` and action calls on a background worker thread and post results back to the window. No window thread waits synchronously on D-Bus.

## 7. Behaviour when `wex-update.service` is absent

Today, `wex-update.service` does not exist yet:
- `Status()` returns `ERROR_NOT_SUPPORTED`.
- Automatic Updates (`wuaucpl.cpl` and System Properties tab) and Windows Update (`wupdmgr.exe`) show plainly: *"This version does not receive updates automatically yet."*
- Every interactive control is disabled (grayed) with that reason visible.
- The notification-area shield stays hidden.

## 8. Notification-area shield and balloon rules

- Implemented in `src/dlls/stobject/updatetray.c` inside `explorer.exe` (`stobject.dll`).
- Shield is **hidden** when the service is absent or when state is `idle`/`no_updates` with `mode != 0` and `index_stale == false`.
- Shield is **shown** when:
  - updates are `available`, `downloading`, `ready`, or `waiting_restart`;
  - `mode == 0` (Automatic Updates are turned off);
  - `index_stale == true` (no new index for 14 days);
  - `state == "error"`.
- A balloon notification (`NIF_INFO`) is shown when updates are `available`, `ready`, `waiting_restart`, or `index_stale`, **at most once per calendar day**. The last shown local day (`YYYYMMDD`) is persisted under `HKCU\Software\WineExplorer\WindowsUpdate\LastBalloonDay`.
- Clicking the shield or the balloon opens `wupdmgr.exe`.
- Right-clicking opens a menu with **Open Windows Update** and **Automatic Updates Settings...**.

## 9. Wording and icon rules

- The Start menu entry name **"Windows Update"** stays (`src/dlls/wexshell/startmenu_view.c`).
- Neither the word "Microsoft" nor any Microsoft logo, sign, or copied text appears in the update windows, pages, icons, or resources.
- Update shield icons are original open art generated by `scripts/generate-update-icons.py` (GPL-2.0-or-later) and recorded in `assets/open_assets.json`: one blue arrow shield for updates everywhere, green tick only when Automatic Updates are on and the last check is fresh, warning amber shield when stale or on error, red cross shield when turned off.
- The "administrators only" shield uses Wine's built-in open LGPL `IDI_SHIELD` (`wine/dlls/user32/resources/oic_shield.ico`) — never a 2x2 coloured-square shield.

## 10. Resolved service contract decisions (stage U2)

1. **`InstallAtRestart`**: only stages the update, and answers when it is staged. The window then asks for a restart the normal way (msgina's `power_mgmt_execute_action` with `POWER_ACTION_RESTART`, for "off" as well) so programs can save or refuse. If the restart is refused or cancelled, the update stays staged for the next restart and the window tells the user. `Cancel` takes the staging back.
2. **`can_configure`**: `true` when polkit answers `yes`, or `challenge` for a member of the administrators group; `false` for everyone else.
3. **`history`**: persisted outside what a rollback takes back, at most 200 entries; each failed or rolled-back update is an entry of its own. Windows show the newest 32.
4. **`summary` and `notes`**: `summary` is one line of at most 200 characters; `notes` is a separate plain-text field of at most 8 KB. Never HTML. Windows display both as plain text.
5. **Session access**: `Status` is readable by every local user from any session; all other methods require an active local session.
6. **Unchanged settings**: `SetSettings` with unchanged `(mode, day, hour)` values emits no `Changed` signal.
7. **APT lock**: `Check` waits up to 10 seconds for APT's lock, then sets `error_code = "apt_locked"`. The window says that another program is installing software and to try again in a few minutes.
