<!-- SPDX-License-Identifier: GPL-2.0-or-later
     Copyright 2026 WineExplorer contributors -->
# Shell responsiveness when storage stalls

Source baseline: WineExplorer `fd1ad47b2aaf2114d6deb5fb4981b4482a305fc0`,
Wine `e3d9087b4d2435ffa90251fb0d5c8491a84ebe52`. `src/` paths are
WineExplorer; `wine/` paths refer to the pinned Wine tree. `wexsearch` is
out of scope. Severity is the effect if the listed call stalls, not a
claim that every path through the feature makes the call.

The measurements below predate the batch 1272 integration. That merge
targets Wine `bee4eb07`; see [the integration review](#batch-1272-integration).

| Area and source | Thread | User action and blocking chain | Severity | Evidence |
|---|---|---|---|---|
| Desktop icons: `src/dlls/wexshell/desktop_view.c:200,371,1666,1803` | Shell UI | Log on, F5, or refresh after a change: `desktop_view_refresh` gets both physical desktop paths, `populate_directory_items` enumerates (`FindFirstFileW` / `FindNextFileW`) and calls `SHGetFileInfoW` with icon and display-name flags for each item. It does not use `SHGFI_USEFILEATTRIBUTES`. | Whole desktop | Observed on F5 |
| Wallpaper: `src/dlls/wexshell/desktop_view.c:438,614,651,659` | Shell UI | Refresh desktop or apply a theme: refresh reloads the configured wallpaper; `desktop_view_load_wallpaper` checks `PathFileExistsW`, then `load_picture` reads and decodes the file. | Whole desktop | Observed on F5 |
| Desktop Recycle Bin: `src/dlls/wexshell/desktop_view.c:258,450,1460` | Shell UI | Refresh or change Recycle Bin contents: `update_recycle_bin_icon` calls `SHQueryRecycleBinW(NULL, ...)` inline before updating the icon. The affected trash backends still need measurement. | Whole desktop | Read only |
| Desktop folder watch: `src/dlls/wexshell/desktop.c:554,564,699` | Dedicated watcher | Start the desktop: watch thread calls `CreateFileW` for the user and public Desktop directories in sequence. A blocked first open can delay both subscriptions; the view's own enumeration above is separate. | Only content | Read only |
| Taskbar icon fallback: `src/dlls/wexshell/taskband.c:111,127,161,312,464,946` | Shell UI | Open a program, or refresh its task button: if no window/class icon was found, a process-icon cache miss queries the executable path and calls `ExtractIconExW` on it. Notifications carrying an already supplied icon don't take this path. | Whole desktop | Observed on the version-resource read in the same metadata path |
| Taskbar folder toolbars: `src/dlls/wexshell/toolbars.c:195,252,1153,1378` | Shell UI | Enable Quick Launch/Desktop or a folder toolbar: `load_items` calls `add_folder_items`, enumerates the folder and looks up each icon using `SHGetFileInfoW`. | Whole desktop | Observed refreshing Quick Launch |
| Tray receiver | Shell UI | Removed: the legacy theme `WM_COPYDATA` message, which let any program of the session have the shell read a file. Display Properties applies a theme in its own process. | None left | Removed |
| Start Programs: `src/dlls/wexshell/startmenu_view.c:348,624,663,686,1167,2063` | Shell UI | Open Programs / All Programs: the menu walks Start Menu folders with `FindFirstFileW` / `FindNextFileW` and populates item bitmaps. For a link, `get_file_icon_bitmap` loads the link and probes the target with `PathIsDirectoryW` before choosing an icon. | Whole desktop | Observed opening the flyout |
| My Recent Documents: `src/dlls/wexshell/startmenu_view.c:2096–2140,330–373` | Shell UI | Open the flyout: enumerate and sort Recent entries, then call `get_file_icon_bitmap` for each displayed link; a healthy Recent folder does not make the target probes safe. | Whole desktop | Observed opening the flyout |
| Desktop shortcut open: `src/dlls/wexshell/desktop_view.c:1027–1053`; `wine/dlls/shell32/shelllink.c:267,1115–1155,2470` | Shell UI | Double-click a shortcut: `execute_item` calls `ShellExecuteW` in the desktop thread. Shell link loading opens the link; for a relative link without an absolute path, `ShellLink_UpdatePath` probes link-relative and working-directory candidates with `GetFileAttributesW`. The shortcut verb also calls `Resolve` before execution. | Whole desktop | Observed activating a link |
| Folder open / refresh: `src/dlls/wexbrowse/explorer.c:626,706–708,766–777`; `wine/dlls/shell32/ebrowser.c:364`; `shlview.c:1391–1426,1492–1529,1544`; `shfldr_fs.c:416`; `enumidlist.c:80` | Folder UI STA | Open a folder, enter a location or refresh: the startup path can parse before creating the window. `BrowseToObject` creates the view, which fills it synchronously. Changes also trigger a synchronous re-enumeration; filesystem `EnumObjects` builds its list with `FindFirstFileW` / `FindNextFileW`. | One window | Observed on folder refresh |
| Folder watch start and close: `wine/dlls/shell32/shlview.c:1434–1477,1556–1585` | Folder UI STA and dedicated watcher | Open, navigate away or close: the view normalizes the PIDL via `SHParseDisplayName`, registers, and checks `PathIsDirectoryW` before spawning the watcher. The worker opens the actual watch with `FindFirstChangeNotificationW`; `stop_watching` joins it with `INFINITE`, so moving the open alone did not make close safe. | One window | Read only |
| Details columns: `wine/dlls/shell32/shlview.c:2373–2417`; `shfldr_fs.c:1077`; `shfldr_mycomp.c:800–852` | Folder UI STA | Switch to Details or scroll: `LVN_GETDISPINFO` calls the namespace's `GetDetailsOf`. This is not a disk call for every filesystem column (some fields come from the enumeration PIDL); the drive size/free columns are a concrete I/O case below. | One window for I/O-backed columns | Read only |
| My Computer: `wine/dlls/shell32/shlview.c:1311,2386`; `shfldr_mycomp.c:90,835,847` | Folder UI STA | Open My Computer in grouped view or switch to Details: grouping and drive classification call `GetDriveTypeW`; Total Size and Free Space callbacks call `GetDiskFreeSpaceExW`. The drive enumeration loop itself adds PIDLs from the drive mask; it is not the free-space query. | One window | Read only |
| Details pane: `src/dlls/wexbrowse/browser_taskpane.c:131,259,312–321,432,688,903` | Folder UI STA | Select a picture, browse a media directory, or paint Other Places: `rebuild` enumerates media candidates and calls `picture_preview` to decode a selected image inline; `paint` asks `SHGetFileInfoW` for place PIDL icons. | One window | Read only |
| Thumbnails/filmstrip: `wine/dlls/shell32/shlview.c:394,438–541,678,2425` | Folder UI STA | Switch views, scroll or change the filmstrip selection: image callbacks call `thumbnail_index` → `make_thumbnail`; image decode uses `GdipLoadImageFromFile`, and folder thumbnails scan for picture files. | One window | Read only |
| Tooltips: `wine/dlls/shell32/shlview.c:2373–2430`; `ebrowser.c:1935` | Folder UI STA | Hover: list-view text/image callbacks can use the same path as display, but this pass did not establish a separate filesystem infotip handler. The browser tree tooltip callback does not look up file metadata. | No separate stall established | Read only |
| Status bar: `src/dlls/wexbrowse/browser_ui.c:950–982` | Folder UI STA | Wait for the selection/count timer: the counts are from the current view, not a filesystem size sum. The same callback runs `taskpane_update`, which can block as above. | One window via pane | Read only |
| Address bar suggestions: `src/dlls/wexbrowse/explorer.c:167–296,377–385,746–777`; `browser_ui.c:871,1089` | Folder UI STA | Navigate or open a folder: `update_path_box` builds the dropdown by enumerating the Desktop namespace, binding ancestor folders and looking up item names/icons. Enter or Go uses `ILCreateFromPathW`. These are dropdown entries; the separate text-search suggestions are out of scope. | One window | Read only |
| Folders tree: `src/dlls/wexbrowse/browser_ui.c:1043`; `wine/dlls/shell32/ebrowser.c:561,1876`; `wine/dlls/explorerframe/nstc.c:375,566,617,790`; `wine/dlls/shell32/shlfolder.c:475–500` | Folder UI STA | Expand a node: `TVN_ITEMEXPANDINGW` fills it via `IShellFolder_EnumObjects`; the child indicator asks for `SFGAO_HASSUBFOLDER`, which can query path attributes and enumerate. Selecting a node also navigates the main view. | One window | Read only |
| Context menu / Send To: `src/dlls/wexbrowse/browser_ui.c:407,546`; `wine/dlls/shell32/shlview_cmenu.c:599–638` | Folder UI STA | Open the selection menu / Send To: build Send To entries by enumerating the folder, loading links and testing targets; probe removable drives with `GetDriveTypeW` and `GetFileAttributesW`. | One window | Read only |
| Properties: `src/dlls/wexshell/desktop_view.c:1131,1204`; `wine/dlls/shell32/shlview_cmenu.c:990,1034,1110,1206` | Invoking UI thread | Open file/folder Properties: the General page queries path attributes, type/icon and disk allocation information. Desktop invokes the Properties verb inline; whether each kind of property page runs in-process needs measurement. | At least one window | Read only |
| Drag and drop: `wine/dlls/shell32/shlview.c:3521–3573`; `shfldr_fs.c:1758–1854` | Folder target UI STA | Drop files onto a folder: the view forwards the call to that folder's `IDropTarget`; filesystem drop runs `SHFileOperationW` on a thread of its own (OS-201, `filedrop.c`). A source of the shell goes on at once (`IAsyncOperation`); another program waits in its `DoDragDrop` until the files are there, as OLE wants it, and its target handles its messages meanwhile: on the desktop's thread there is the taskbar and the Start menu, too. | None for the shell's windows, the desktop and the taskbar; a foreign source for the length of the copy | Done, `x11-desktop-drag.sh` |
| File operation start: `src/dlls/wexshell/desktop_view.c:1097–1128`; `src/dlls/wexbrowse/browser_ui.c:300–348`; `wine/dlls/shell32/shlfileop.c:1051,1103,1455–1505` | Invoking UI thread | Delete on Desktop or Copy/Move To in Explorer: `SHFileOperationW` synchronously parses sources/destination (wildcard enumeration and attributes), before dispatching copy/move/delete. | Whole desktop for Desktop delete, otherwise one window | Observed on Desktop delete; folder operations read only |
| File operation progress/cancel: `wine/dlls/shell32/shlfileop.c:324,638–650,1253,1495–1516,1940–1944,2059–2109` | Invoking UI thread | Copy/move: legacy copy uses `CopyFileW` on the calling thread, not an interruptible progress worker. Confirmation cancellation and `fAnyOperationsAborted` do not cancel a stuck copy. The separate `IFileOperation` move path reports progress inline around operations, not while blocked inside one. | One window for folder operations | Read only |
| Open / Save dialogs: `src/dlls/desk.cpl/desktop_page.c:200`, `src/programs/mspaint/main.c:633,668`, `src/dlls/mmsys.cpl/mmsys.c:417`; `wine/dlls/comdlg32/filedlg.c:1848,3550–3565,3631`; `itemdlg.c:590` | Calling applet/app dialog thread | Browse for a wallpaper/sound or open/save a picture: project callers enter the stock common dialog synchronously. Classic dialog probes initial files and populates Look In with namespace enumeration and icons; its view has the shell view exposure above. The modern dialog also has an inline filename existence check. | One dialog and its modal owner | Read only |
| Disk-related panel: `src/dlls/powercfg.cpl/powercfg.c:274–300` | Power Options dialog thread | Initialize Hibernate tab: `GetDiskFreeSpaceExW(NULL, ...)` queries the **current directory's drive**, not necessarily the system drive. Display Properties is another disk-reading applet (`src/dlls/desk.cpl/desktop_page.c:86,114,139,224`), enumerating wallpaper sources during refresh. No separate project Disk Management/Defragmenter implementation was identified in this pass. | One property sheet | Read only |

Totals: 27 rows. Nine are desktop-wide only, fifteen are window-scoped
(including Properties, whose desktop impact is unverified), one spans
desktop and window depending on the caller, one is background-only, and
one has no separate stall established. Runtime evidence below qualifies
the source-only classifications.

## Reproduction

On Linux with a WoW64 build and both MinGW compilers, run, for example:

```sh
bash scripts/ui-freeze-test.sh /path/to/build/wow64 /path/to/owned-output desktop 64
```

Each invocation creates a new prefix and home, and preserves its logs.
Cases are `desktop` (F5), `shortcut` (open a selected Desktop link),
`drive` (My Computer, switch to Details), `folder` (folder refresh), and
`server` (open a test file on `T:` and inject delays only in wineserver).
`close` verifies view destruction and shell exit while the Desktop
listing gate is held. `visual` needs Python 3 and Pillow with XCB
support; it measures the first X11 frame with all 60 numbered files
and checks icon and label pixels through F5.
The desktop case stalls a real test subdirectory of Desktop, separate
from `T:`; the other cases use aliases of the same stalled directory.
The test arms the gate only after collecting the window handles
and sampling them against healthy storage. The separate probe sends
`WM_NULL` with a 500 ms timeout. A test-owned canary window on a different
thread provides a control. The drive details and folder refresh samples
do not test startup or the full feature inventory.

`stalls.log` records Unix PID/TID, comm, intercepted function and path.
Compare its PID to the printed foreground wineserver PID. If the sampler
itself fails to finish with that PID blocked, do not report the missing
samples as 500 ms window timeouts: an RPC to the server need not return
within the message timeout. A call match from an unrelated thread is
also not proof that the tested UI command stalled. An empty log means
the case did not exercise an intercepted call.

The interposer is for a healthy test filesystem. It covers the exported
glibc calls, not raw syscalls or libc-internal calls that bypass symbol
interposition. It follows existing symlinks for matching (including
directory FDs and Wine drive aliases), rather than modelling the precise
kernel semantics of no-follow calls on a real mount.

### Unchanged baseline

WoW64 build in `wexgpo3`, 64-bit sampler, 17 windows including the canary.
Initial fixture runs failed to find the project desktop after `wineboot`,
or produced a CRLF `READY` the host did not match. The measured runs
restarted the owned server after boot and used binary probe stdout.

| Action | While gate held | First intercepted call |
|---|---|---|
| Desktop F5 (initial shared-alias fixture) | 14/17 timeouts (500–513 ms); desktop and tray each 500 ms. Two folder windows and canary replied in 0–1 ms. | Shell UI `lstat` on `Desktop/FreezeMount`. |
| Open the desktop link | 14/17 timeouts (500–512 ms); desktop 500 ms, tray 501 ms. Two folder windows and canary replied in 0–1 ms. | Shell UI `fstatat` on `dosdevices/t:/.pif`. |
| Switch My Computer to Details | 14/17 timeouts (500–503 ms); desktop and tray each 501 ms, both folder windows and canary 0 ms. This run caught a desktop-thread drive probe, **not** a confirmed free-space stall in My Computer. | Shell UI `stat` on `dosdevices/t:`. |
| Refresh the stalled folder | 1/17 timeouts: that folder at 501 ms. All other windows including tray, desktop and canary replied in 0–4 ms. | Folder UI `fstatat` on the stalled path's `desktop.ini`. |
| Server-only `CreateFileW` test | All 17 controls replied before arming. No armed samples completed in 20 s; sampler resumed when the gate was removed. | PID/TID 2316352/2316352, `wineserver`, `open` on `dosdevices/t:/server-open.txt`. |

The server-only case goes through the `create_file` request in
`wine/dlls/ntdll/unix/file.c:4303`, its synchronous handler in
`wine/server/file.c:1025`, and `open_fd` in `wine/server/fd.c:2098`.
No Wine server change was made. Client workers cannot keep window RPCs
responsive if this server request is itself stalled.

### Desktop refresh repair

The user and public Desktop directories now each have a background
snapshot; the view keeps its previous snapshot until a replacement is
ready. The Recycle Bin query also runs off the UI thread. It must move
with the listing: listing-only runs still timed out on the desktop and
tray. A trace stopped before returning from the trash query while the
listing worker was in `lstat`. Wine's directory enumeration holds the
process-wide `dir_mutex` (`wine/dlls/ntdll/unix/file.c:2633–2658`).

| Sampler | Desktop F5 before: desktop / tray | After: desktop / tray | Unrelated windows after |
|---|---|---|---|
| 64-bit | 500 / 500 ms, both timed out | 0 / 1 ms, both replied | Both folder windows and the canary replied in 0 ms |
| 32-bit | 501 / 501 ms, both timed out | 1 / 1 ms, both replied | Both folder windows and the canary replied in 0 ms |

These are paired runs with the isolated real Desktop subdirectory.
The interposer recorded `lstat` on `Desktop/FreezeMount` in all four
runs; after the fix the blocked TID was a worker, not the shell UI TID.
Both architectures of `wexshell` built. The existing
`scripts/wexbuild-root/x11-desktop-click.sh` passed with both refresh
changes, including click, drag, Folder Options and Recycle Bin checks.
The native gate self-test and both Windows probe builds passed.

The job owns its input, result, event and module reference. Refresh
coalesces requests per path; the UI waits at most 50 ms total for
listings and polls pending completions thereafter. The view drops stale
results and releases its job references without joining on destruction.
At this stage there was a cap of eight jobs and one active job per key.
A blocked
directory enumeration can still delay that directory's entire snapshot,
including healthy siblings not yet returned by Wine, and the trash
content can wait behind Wine's directory lock.

#### Follow-up: shutdown and healthy Desktop presentation

The close test sends `WM_CLOSE` to the actual desktop *view*, checks
that it no longer exists, pings the remaining tray, posts `WM_QUIT`
to the shell UI thread, and waits on the shell process handle. The
Linux gate stays held throughout. The unchanged shell fails at the
1-second close deadline; its blocked `lstat` is on the main TID.

| Probe | Unchanged: close / exit | Listing repair, 50 ms initial wait | Listing repair, up to 1 s initial wait |
|---|---|---|---|
| x86_64 | Close timed out; exit not attempted | 7 / 19 ms | 6 / 19 ms |
| i386 | Close timed out; exit not attempted | 5 / 17 ms | 6 / 17 ms |

| Probe | Unchanged: launch to all icons / F5 handler | 50 ms initial wait | Up to 1 s initial wait |
|---|---|---|---|
| x86_64 | 1859.9 / 545 ms | 1653.8 / 109 ms | 3103.0 / 235 ms |
| i386 | 1841.7 / 537 ms | 2152.9 / 137 ms | 1970.5 / 110 ms |

These are samples from fresh Xvfb prefixes on the same WoW64 build.
The probe width does not change the shell's architecture. Launch time
includes loader, service and shell startup, and varies substantially.
Fixture file pages were discarded with `POSIX_FADV_DONTNEED`; shared
filesystem metadata and system DLL caches were not flushed. The 50 ms
startup policy showed a namespace-only frame before the physical icons
in both successful runs. With a one-second budget **only at view
creation**, both runs showed the complete icon set in the first
nonempty sampled frame. That does not establish logon-time parity:
the observed full-desktop times were still later than the unchanged
runs. F5 kept the 50 ms listing budget. Every successful visual run
showed zero dropped or changed icon cells through F5 and for a second
afterward (roughly 21–29 ms between the frames bracketing completion).
F5 handler round-trip is not a paint timestamp; the icons remained
visible throughout sampling. Shorter transients may escape sampling.

Earlier fixture attempts that missed the shell view or tried to track
custom shortcut icon colors did not produce visual measurements.
A failed PID-matching close attempt logged the real Explorer's worker
PID/TID; the foreground Wine loader PID was not the final Explorer PID
under WoW64. The final gate check uses the test prefix's unique Desktop
path and `explorer.exe` in the interposer log.

#### Follow-up: Programs and My Recent Documents

The `programs` and `recent` cases open the default two-column Start
panel, arm a stall on the target of an otherwise local shortcut, and
open the flyout. There is no `T:` alias in these cases. `fstatat` on the
target stalled on the shell UI TID before, and on an icon worker after.

| Flyout / probe | Before: Desktop / tray / Start panel | After: Desktop / tray / Start panel |
|---|---|---|
| Programs / x86_64 | 501 / 501 / 500 ms, timeouts | 1 / 0 / 0 ms, replies |
| Programs / i386 | 500 / 500 / 500 ms, timeouts | 0 / 0 / 1 ms, replies |
| Recent / x86_64 | 500 / 500 / 500 ms, timeouts | 0 / 1 / 1 ms, replies |
| Recent / i386 | 500 / 500 / 500 ms, timeouts | 0 / 1 / 0 ms, replies |

Before, 15 of 16 windows timed out in each run, and the flyout
wasn't visible. After, all 16 replied, and the flyout was visible
while the gate was still held. The canary replied in all eight runs.
The first Programs repair runs did not hit the gate within the icon
budget. Priming the directory snapshots and prioritizing the current
flyout over nested menu icons made the paired case exercise the worker.

Programs and Recent listings are now plain snapshots with a shared
50 ms wait budget for refresh and icon jobs. The UI uses known names
and supplies a generic icon when extraction hasn't finished. It drops
unused icon results; reopening the menu requests icons again. The
eight-job cap is unchanged. This test did not cover classic-menu
presentation, a stalled Programs or Recent root, or launching a
stalled target. A cold or blocked subtree can still delay publication
of its root snapshot. The existing Start skin acceptance runner
was skipped: it remounts/chmods the machine's X socket directory
and uses directories outside this assignment.

#### Follow-up: folder toolbars

The `toolbar` case refreshes the default Quick Launch band using
the tray's normal `WM_THEMECHANGED` path, with an isolated directory
inside Quick Launch stalled. Keeping the last successful per-folder
listing lets the band keep drawing while the next listing is blocked.
The worker owns its listing and icons, and the band drops its job
references on destruction. The loader uses the existing eight-job
cap and a 50 ms foreground budget per band.

| Probe | Before: Desktop / tray / toolbar | After: Desktop / tray / toolbar |
|---|---|---|
| x86_64 | 500 / 501 / 500 ms, timeouts | 0 / 2 / 1 ms, replies |
| i386 | 501 / 501 / 500 ms, timeouts | 1 / 2 / 0 ms, replies |

`lstat` on the test directory moved from the main TID to a worker;
the canary replied in all four measured runs. Two initial baseline
attempts looked up the toolbar by caption and failed to find it;
the measured runs identify the default band by window class.
Other toolbar kinds use the same loader but were not exercised here.

#### Follow-up: task-button executable metadata

The `task` case starts an iconless test program with its executable
on the test path, then shows its first task window after arming.
The task's group description lookup was another blocking executable
read on the same path, before the icon fallback. Both now share a
`path_job`; the task can draw a generic icon and basename until the
result is ready. Published window icons still take precedence.

| Probe | Before: Desktop / tray / task band | After: Desktop / tray / task band |
|---|---|---|
| x86_64 | 500 / 500 / 501 ms, timeouts | 2 / 1 / 1 ms, replies |
| i386 | 500 / 501 / 500 ms, timeouts | 0 / 1 / 0 ms, replies |

`fstatat` on the test executable moved from the main TID to a worker;
the canary replied in all four runs. The first build failed because
Wine's RPC headers define `small` as a macro. Renaming the fields to
`small_icon` and `large_icon` fixed both builds. The fixture sampled
window responsiveness, not pixel parity for grouped buttons or Alt+Tab.

### Design decision for the remaining rows

The other inventory rows are not repaired. In particular, the link
activation and folder-window stalls are confirmed, but the drive
free-space row has not yet been reproduced in isolation. In a rerun on
the repaired build, opening the link still timed out on desktop/tray
at 500/501 ms. The drive scenario still blocked the desktop/tray at
502/500 ms on a shell-UI `stat` of `T:`; My Computer replied in 0 ms.
This second drive probe is not explained by the now-background trash
query and still needs attribution. Keep using
bounded STA jobs for metadata that can return detached values (paths,
PIDLs, icons and bitmaps), with no window or apartment-owned object held
by the worker. Use that approach for the remaining desktop metadata
callers and give folder views a single navigation generation across
enumeration, selection details, thumbnails and watch registration.

Do not run the whole shortcut verb or file operation on arbitrary
Explorer threads as a substitute: Wine's shell execution changes the
process current directory (`wine/dlls/shell32/shlexec.c:554,585,1442–1452`),
and mutating operations have confirmation, progress, cancellation and
undo semantics. Recommend an isolated, bounded command broker for those
actions, with UI-owned confirmation and progress. Agree separately on
the boundary for genuinely stuck server-side I/O: an in-process job or
a helper in the **same wineserver** does not remove that failure mode.
The server was intentionally left unchanged.

## What is left first: the server's own file calls

The largest remaining risk is not in the shell. The wineserver opens files, and directories for a listing, in its only thread. On a
share whose attributes are still cached the client's `stat` passes and the server's open then hangs, and with it every program of
the prefix (the `server` case under Reproduction shows it). That needs a design of its own.

## Follow-up: Wine directory query lock (Part A)

Audited at the Wine pin above. `NtQueryDirectoryFile` is the only
consumer of `dir_mutex` (`dlls/ntdll/unix/file.c:2633–2658`). It holds the
lock from saving `.` and changing the process cwd to the directory FD
through restoring the cwd. Under it:

- The directory-cache RPC gives the client a slot for a server directory
  object, not for a pathname. Duplicated handles share the filter and
  scan cursor; separately opened handles have independent cursors.
  `get_cached_dir_data` applies freed slot indices, resizes the table,
  builds/invalidates snapshots and resets the cursor if requested.
  The server marks returned freed indices reusable **before** the client
  consumes the reply (`server/change.c:157–214,1201–1224`). Moving the
  RPC and processing its reply under separate locks can apply an old
  free notification to a newly reused index.
- `read_directory_data` builds and sorts the names; `get_dir_data_entry`
  refreshes each entry's stat, reparse tag and DOS attributes and
  advances the cursor according to the requested buffer and flags.
  These functions have caller or snapshot-owned buffers. The Unix
  directory stream and exact-name fast paths use the temporary cwd.
  The VFAT path seeks and restores the offset on the underlying open
  file description. Both the stat and xattr calls in `get_file_info`
  currently depend on the cwd. The ordinary wrong-case pathname lookup
  in `find_file_in_dir` already uses `openat`/`fstatat` and does not
  acquire `dir_mutex` directly.
- The pinned `mutex_lock` is a plain pthread lock, not the
  signal-masking `server_enter_uninterrupted_section`; the latter
  protects short server transactions and also masks SIGQUIT.
  A killed thread must not leave the cwd changed, a shared cache entry
  permanently busy, or a cache release notification unprocessed.
  Case-sensitivity detection also has its own `fs_cache_mutex` on the
  guarded platform path; disk work must not migrate under that lock.

Part A is deferred: replacing the mutex alone leaves the process-wide
cwd race; separating the cache without a directory-object lifetime
and slot-reuse protocol risks stale handles and corrupted cursors.
Even with an FD-relative implementation on Linux, this environment
cannot establish compatibility for the `getattrlist` case-insensitive
name path or the VFAT short-name/offset path. Recommend an FD-relative
metadata patch first (including an equivalent xattr strategy for each
supported platform), then a short cache-publication transaction with
refcounted entries and an owner-death policy for same-handle I/O.
Require explicit duplicate-handle, close/reuse, thread exit and fork
tests as well as native coverage for the platform paths before
replacing the lock. No Wine or server code changed; no Part A regression,
stress or performance numbers are claimed.

### Wallpaper refresh

The `wallpaper` fixture sets a pink BMP in the disposable prefix, verifies
the painted desktop, gates the BMP path, and posts F5. Times below are
desktop view / tray replies to `WM_NULL`, in ms.

| Probe | Before | After |
|---|---|---|
| x86_64 | 501 / 501 (both timed out) | 0 / 1 (both replied) |
| i386 | 500 / 501 (both timed out) | 0 / 0 (both replied) |

Both post-fix runs intercepted the BMP `fstatat` on an Explorer worker
instead of its main thread. The pink pixel remained painted with the gate
held. The desktop keeps its last bitmap and style until the current
request finishes; switching paths or destroying the view drops the
pending result. Both wexshell targets built. A stalled non-BMP WIC
decode and healthy wallpaper transition latency were not measured.

### Theme messages: removed

The receiver of the legacy `WM_COPYDATA` selector `0x57455448` blocked desktop and tray for as long as the file did not answer. Nothing
sends it any more, so receiver, defines and test case are gone.

### Remaining drive probe: network tray traffic

The armed `drive` fixture does not establish a My Computer free-space
stall. A native stack at the main-thread `stat` of `dosdevices/t:`
resolved to `get_drives_info` -> `find_drive_nt_root` during
`NtOpenFile`. The same shell thread's Wine trace shows an open of
`\\??\\unix\\proc\\net\\dev`. The caller is the Connections Tray
traffic timer (`netshell/nettray.c` -> `net_backend_get_traffic` ->
`read_interface_counters`). Wine maps the Unix file to a drive and
stats every drive alias under its drive-identity cache mutex. The
separate `GetDriveTypeA(T:)` seen during setup is from `SHGetFileInfoW`
on the test shortcut, already on a desktop listing worker.

The network tray now uses `path_job` for both traffic and the existing
background status snapshot. It has one in-flight job, retains the
previous icon while waiting, discards outdated samples, and no longer
joins a blocked status job at shutdown. Both netshell targets built.

| Probe | Before: Desktop / tray / My Computer (ms) | After (ms) |
|---|---|---|
| x86_64 | 501 / 500 (timeouts) / 1 (reply) | 0 / 0 / 0 |
| i386 | 501 / 502 (timeouts) / 1 (reply) | 0 / 0 / 0 |

Both after-runs hit the same `stat` on an Explorer worker. The
drive-identity cache lock is unchanged; other Unix-path opens that
need it can still wait behind the stalled probe. Actual free-space
latency and network icon animation were not measured.

### Opening desktop shortcuts

The `shortcut-action` fixture activates a local `.lnk` to a stalled
folder. It keeps the gate held past the 250 ms preflight, samples the
windows, then releases the gate and checks that the target opens.

| Probe | Before: Desktop / tray (ms, timeouts) | After (ms, replies) |
|---|---|---|
| x86_64 | 501 / 500 | 0 / 0 |
| i386 | 500 / 501 | 0 / 0 |

Before, the Explorer main thread blocked checking `FreezeTarget.pif`
during `ShellExecuteW`. After, a shell worker blocked on the target and
a separate Explorer PID reached the `.pif` check with the gate still
held. Both target windows opened after release. Both ungated shortcut
controls also opened their targets. Startup of the helper is not needed
when the preflight answers; those controls did not measure focus or
click-to-open latency. Earlier baseline runs reached the expected
timeout and opened the target but the runner exited 1 when it removed
the gate twice; the corrected baseline returned 0 at each width.

The worker loads the link without resolving it interactively, and
checks the item, stored target and working folder. The fast path keeps
the original `ShellExecuteW`; the slow path uses the same verb and flags
via `ShellExecuteExW` in an Explorer helper. Wine's `start.exe` performs
additional fallback and error handling and is not equivalent. A quick
probe is not a guarantee: a path can stop answering after the check or
link resolution can search locations not present in the stored link.

### Deleting from the desktop

The `delete-action` fixture selects an otherwise empty test folder and
presses Delete while the folder is held. After sampling it releases the
gate, answers the folder confirmation, and checks that the folder
actually moved to the test prefix's Recycle Bin.

| Probe | Before: Desktop / tray (ms, timeouts) | After (ms, replies) |
|---|---|---|
| x86_64 | 501 / 500 | 0 / 1 |
| i386 | 500 / 500 | 0 / 0 |

After the repair, the preflight and the separate delete process both
reached the gate. That process owned the confirmation dialog at both
widths. The ungated `delete-local` runs instead confirmed in the shell
process, and both recycled the folder. The first baseline attempts
measured the stall but failed to confirm: Wine paints the prompt rather
than exposing it as static control text. The corrected probe matches
the folder confirmation by caption and buttons in the disposable
desktop; both corrected baselines passed.

The preflight checks the item being deleted, not the target of an
unrelated link. The healthy path retains the original owner and flags;
the helper runs the same `SHFileOperationW(FO_DELETE, FOF_ALLOWUNDO)` and
the view refreshes on completion without waiting for it. In-flight
helpers are limited to one per item and eight total; closing the view
only closes their process handles. Mixed healthy/stalled selections,
cancel and a directory with a separately stalled descendant were not
covered by this fixture.

### Final regression checks

- Both WoW64 `wexshell` and `netshell` targets built. All repaired Part C
  paths above have paired gate results with x86_64 and i386 samplers.
- On the final build, closing the view / ending the shell under a held
  desktop listing took **9 / 20 ms** (x86_64) and **7 / 13 ms** (i386).
  The same build showed all 60 icons at **1491.3 ms** and **1333.6 ms**,
  respectively, from shell launch. F5 returned in **105 ms** and **106 ms**,
  with no sampled frame missing or moving an icon. These are single runs,
  not a startup-latency guarantee.
- `test_folder_options.py` passed all seven tests in the pinned WSL tree
  before and after the changes. An initial run from the Windows checkout
  failed (two failures, five errors) because that checkout did not contain
  the Wine sources the test expects.
- The existing `network-module-probe.c com` passed with zero failures
  at both widths. Its report path was redirected into each disposable
  prefix; the COM service, tray menu and network dialogs were exercised.
  The full network matrix and the older X11 desktop click/Start skin
  runners were not rerun: their wrappers use shared paths, mount
  setup or name-based process cleanup outside this lab's rules.
- The final action runs verified that the shortcut and delete helpers
  exited at both widths before the test stopped their wineservers.
  Earlier shortcut runs stopped the server as soon as the target
  appeared and left four test helpers; those exact PIDs were stopped.
  The runner now waits for helper exit while its server remains live.

### Review follow-up: Start list freshness (C1)

The `recent-fresh` and `programs-fresh` fixtures leave the Start panel
open without visiting the flyout, then add a document to Recent or
install a program shortcut. Both new items were missing on the previous
build and present on the first flyout after the fix, at both probe
widths. The oracle is Wine's menu trace from the shell process. Earlier
probe attempts failed to inspect cross-process menu handles; they are
not counted. Both wexshell targets built.

### Review follow-up: Programs icons (C2)

The Programs snapshots now queue icon reads even if no flyout is open.
The bounded cache keeps icons by path, last-write time and icon size;
a theme change discards the cache. An open flyout retains its own icons
and replaces placeholders through the existing bitmap callback without
changing the menu layout.

`programs-art` installed 150 local shortcuts before starting each
disposable shell. On its first Programs opening, the fixture counted
the initial bitmap assignments, then counted late replacements while
the popup was still open. A trace-only build of `origin/master`
(`fd1ad47b`) counted the same extraction fallback as generic.

| Probe | Master generic initially | Cached generic initially | Late replacements |
|---|---:|---:|---:|
| x86_64 | 0/150 | 3/150 | 3 |
| i386 | 0/150 | 0/150 | 0 |

Both wexshell targets built. These runs used new prefixes on local
storage, not an OS cache flush; the trace counts icon assignments,
not pixels or popup opening latency.

### Review follow-up: the icon queue (C2, C3), and asking less often

- Each kind of icon has a limit of its own (Programs four, My Recent Documents three, task buttons two) and
  four of the 13 ordinary shell job slots cannot be used by icons. Listings, wallpaper and preflights share those slots and can still contend.
  `recent-quota`: with
  eight dead links in My Recent Documents three workers hang and a new file is on the desktop after 117 to 215 ms.
- The icons of Programs are read by up to four workers from one queue. A thread for each icon was slow on a busy machine: with four
  busy loops on the two processors of the test, 8 to 22 of 150 icons came while the menu was open, now 79 to 98. On a machine with
  a load of about 9 the first opening after the start shows no generic icon, at 18 between 0 and 102 of 150, and each of them came
  while the menu was open. A generic icon is asked for again at the next opening.
- A timer that waits for something asks every 50 ms for the first second and once a second after that (`path_job_poll_delay`).
- A wallpaper that is asked for again while it is being read is read once more, so a rewritten file shows its new picture.
- A shortcut whose program is not there gives a general picture. It counts as such and is asked for again at the next opening, so a
  program on a drive that comes later gets its own (`programs-late`).
- The icon workers read the theme's icon pack while the shell may drop it (`shellres_reset` after a theme change): one lock in
  `src/dlls/wexres/shellres.c`, held until the picture has been taken out. Test: `scripts/shellres-threads-test.c`.
- Known limits: the icons of Programs are kept by the shortcut's path and time, so a program that is updated in place keeps its old
  icon until the shell or the theme starts anew. Four shortcuts in Programs that point to a dead share hold all four workers, and
  icons that are not kept yet stay general until the share answers; the menu itself opens and works.
- Not done: several items deleted at once on a dead share still wait 250 ms each.

### Batch 1272 integration

- B359: both the desktop thread after a successful preflight and the
  separate delete helper call `desktop_delete_path`. Its double-NUL
  source list is checked before `SHFileOperationW`; the check only
  reads the name and can show a warning. The browser's Copy/Move To
  guard and Wine's selection, clipboard and recursive folder checks
  are unchanged. Existing non-shortcut opening and Properties paths
  are not made asynchronous by this merge.
- Jobs own their inputs and results. The UI may drop its reference
  without joining; the worker's reference and module pin remain until
  it finishes. Results are read or transferred only after completion
  is signaled. Direct `WM_CLOSE` now frees the desktop item snapshot
  and clears the view handle, too. A modal menu or delete prompt cannot
  resume a selection after the view closes. Launched actions still
  outlive the view; its process handles are closed on destruction.
- Programs theme resets discard superseded items still in the queue.
  A blocked worker retains only its own in-flight item, so repeated
  resets cannot accumulate obsolete queues. Queue and cancellation
  state are synchronized between workers and the UI.
- The original `shortcut` fixture (a link to a held DOS drive alias)
  still timed out on the desktop and tray, even when the script exited
  zero. `CreateProcessW` on the desktop thread can wait for the lookup
  held by the preflight. Helper startup has its own eight job slots
  and no longer runs on the desktop thread. The fixture now requires
  replies from both windows; both replied with both probe widths.
- Reassembled batch 1272 against Wine `bee4eb07` and rebuilt WoW64.
  Tests ran in `wexcopilot` with a fresh prefix and Xvfb under
  `unshare -n`. Widths below refer to the probes, not to a change
  in the architecture of the running desktop.

| Check | x86_64 | i386 |
|---|---|---|
| F5 while Desktop listing was held: Desktop / tray reply | 5 / 1 ms | 1 / 1 ms |
| `WM_CLOSE` then shell exit during a held Desktop listing | 6 / 25 ms | 13 / 57 ms |
| `WM_CLOSE` with an icon menu or a delete prompt open | Both passed; second folder remained | Both passed; second folder remained |
| B359 matrix and direct `/wex-desktop-delete` | 49 checks passed; helper warned and kept both files | 49 checks passed; helper warned and kept both files |
| Switch to High Contrast Black while one Programs link was held | 8/8 healthy link icons loaded | 8/8 healthy link icons loaded |
| Icon-pack reset stress | 2,202 icons, zero missing | 1,613 icons, zero missing |
| Healthy F5, no missing or changed icon cells | 193 ms | 108 ms |

On unmodified batch 1272 the held-listing close test failed at both
widths. The icon-pack stress run failed to complete at both widths
(x86_64 reported a page fault). The healthy F5 controls took 969 and
493 ms, with no missing or changed cells. The separate healthy shell,
folder and Start screenshots showed the same layout once painted;
the first x86_64 baseline folder capture was before its task pane
filled. The captures are not a pixel identity or startup timing claim.

The My Computer Details fixture never intercepted its drive path at
either width, so it did not establish behavior under a drive-space
stall. The server-only control returned failure at both widths:
the sampler completed only after the gate on the foreground wineserver
was released. That known limit is outside the client-worker fix.

### Batch 1275 integration (the milestone's shell)

The milestone was written before the jobs. What it does on the desktop, in the tray and in the Start menu now follows the same rules:

- **The files can come after the first drawing**, so one function (`place_items` in `desktop_view.c`) puts the icons in their places
  for every showing. An icon with a stored place goes there whenever its folder has been read. While a folder has not answered, the
  cells of its files stay free (`get_reserved_places`) and their stored places are not taken for those of deleted files
  (`tidy_stored_places`). Test: `scripts/wexbuild-root/x11-desktop-late.sh`, with a Desktop that cannot be read and one that hangs.
- **Arrange Icons By** size, date and type uses what the listing's job has read with the folder. The command asks for a new listing
  and waits 250 ms for it at the most. The picture of 48 pixels ("Use large icons") is taken in the job too.
- **A change from outside** (`watch_desktop`) is noticed by a thread that opens the folders itself, and starts a listing without a wait.
- **Paste and Paste Shortcut** run on a thread of their own; the window's thread only takes the paths from the clipboard.
- **The user's name and picture** in the Start menu come from a job (AccountsService and a file). The opening waits 50 ms for them the
  first time and shows the logon name until they are there.
- **The network icons**: the worker reads the traffic as well as the connections, and the window waits two seconds for it at its end.
  The list of wireless networks opens in a process of its own from the tray.

A folder that is not there counts as "not read" for the places of its files (`files_are_known`): they stay stored and their cells free
until the folder is back. So does the user's own folder when there is nothing at all in it, as in the place of a share that is not
mounted; not the Public Desktop, a local folder, which is empty whenever its last shortcut is gone.

Two locks in Wine made the shell's thread wait although only a job was held; both are mended with this batch (no taskbar before). The test
above has a case for the first; the second is in `kernel32:profile`, since the shell itself no longer goes that way:

- ntdll listed all folders of a process under one lock (B383). In a first logon `shellfolders.c` makes the folder shortcuts "My
  Pictures" and the like on the shell's thread, so a Desktop that hung held up the taskbar.
- kernel32 opened every .ini file under one lock (B388): a job that read the `desktop.ini` of a folder that a shortcut on the desktop
  points to, and that does not answer, held up the shell's start. Still so: an .ini file that opens but then does not give its contents,
  and one that is **written** on a share that does not answer, stop every other .ini access of the process.

**The pictures of the desktop's files** come apart from their names (B389, `desktop_pictures.c`), because a shortcut's picture is in its
target. The listing gives names, types and places; until a file's own picture has been read it has that of its kind (folder, shortcut or
extension). `x11-desktop-late.sh` has the cases.

- Up to four readers (`MAX_DESKTOP_ICON_JOBS`) take the pictures from a queue. A thread for each file was several times slower in the Start
  menu, and a hanging thread cannot be given up on without leaving it behind, so their number is the limit. Files and the shortcuts
  themselves come first, then shortcuts to the system drive. Of the shortcuts that lead to one place (a server, a drive, or the first two
  folders of `C:` and `Z:`) one is read at a time, so a share that is gone holds one reader however many shortcuts lead to it. Four such
  places hold all readers: shortcuts to anywhere but the system drive then keep the general picture until one of them answers.
- A refresh keeps the picture of a file with the same name, size and time until the new one is there, and does not ask again for one that
  is still waited for. A picture that comes redraws its own cell; the items stay, so a drag, a selection or a menu goes on.
- shell32 opens the file with the picture under the one lock of its picture cache (`SHELL32_SicCS`). A job that asks for a shortcut's
  picture therefore touches the target first (`desktop_picture_wait_for_target`, also in the toolbars and the Start menu); otherwise a
  dead **program** would hold up every picture in the shell, those of its window's thread too.
  Without that touch still: a folder whose `desktop.ini` names an icon file, and an Internet shortcut with an `IconFile`. When that file
  is on a share that does not answer, shell32 holds the lock.
- The start with 300 files (200 texts, 60 shortcuts, 40 folders; 2560x1600, WSL `wexgpo3`, 2026-12-25, load 1.4 to 2.3): the names after
  2.4 s and the last picture after 3.5 s (median of 6); before, everything at once after 5.6 s. The finished desktop is the same, pixel for
  pixel. With two dead shortcuts among four files the desktop is drawn 0.4 s later than when all answer.

Not part of this: a symbolic link on the desktop to a folder that does not answer holds up the listing itself, which asks for its
attributes. Folder windows fetch their pictures on
workers of their own (`wine/dlls/shell32/iconasync.c`, B392, below); both go by one rule for what hangs as a whole (`include/wine/wex_place.h`). A toolbar's folder is still listed together with its pictures.

`watch_desktop` opens the user's Desktop, the Public Desktop and the registry's notifications on one thread, one after the other. While
the user's Desktop hangs, changes in the Public Desktop and of the settings are therefore not noticed; F5 shows them. A thread for each
would mend that. A folder that goes away while the shell runs is tried again every 5 seconds once that was noticed (by a change in it, or
by a listing), and the desktop shows its files again by itself. Not noticed: a share that is mounted again over its empty folder; F5.

Still on the shell's thread: New Folder and New Text Document on the desktop; the pictures of the pinned and frequent programs in the
Start panel, now also those of the registered browser and mail program; the list of wireless networks when the Start menu opens it;
connecting to the system bus once when the tray's window is made; the power schemes and the volume icon (`src/dlls/stobject`), which ask
logind, the processor's profile and the sound server on their timers and when something changes.

## Folder windows and file dialogs (B392, batch 1275)

Baseline: WineExplorer `fa490c5c` (`origin/master`), Wine `bee4eb0` (`origin/development`, batch 1272).
All Wine paths below are relative to the Wine tree (`dlls/shell32/...`).

### F1. Measured UI-thread stalls (`scripts/ui-freeze-preload.c`)

Fixture `C:\LateTest`: ten ordinary files (`file00.txt`..`file09.txt`), a shortcut to a dead folder
(`dead-folder.lnk` -> `T:\hang\dead-folder`), a shortcut to a dead program without explicit icon
(`dead-app.lnk` -> `T:\hang\dead-app.exe`), and a shortcut with explicit icon location
(`dead-app-icon.lnk` -> `T:\hang\dead-app.exe,0`). `T:\` maps to a healthy directory whose
`hang/` subdirectory is gated by `scripts/ui-freeze-preload.c` (`WEX_FREEZE_PATH=$prefix/troot/hang`),
so Wine process startup is not blocked while every file call below `T:\hang\` hangs until release.

Baseline run (`scripts/wexbuild-root/x11-folder-late.sh`, 64-bit, 96 DPI, `/root/small/baseline-late2`):

| Scenario | Intercepted call (`WEX_FREEZE_LOG`) | Result before fix |
|---|---|---|
| Explorer folder window (`explorer.exe C:\LateTest`) | `explorer.exe` main TID `fstatat .../dosdevices/t:/hang/desktop.ini` | `PING_TIMEOUT` at 734 ms; `LVM_GETITEMW` timed out (`err=1460`) on item 0 |
| `IExplorerBrowser` with tree (`EBO_SHOWFRAMES`) | `probe64.exe` main TID `fstatat .../dosdevices/t:/hang/desktop.ini` | 15/15 `WM_NULL` pings timed out (101–106 ms), hung until 30 s timeout (`rc=124`) |
| File Open dialog (`IFileOpenDialog`) | `probe64.exe` main TID `fstatat .../dosdevices/t:/hang/desktop.ini` | Hung until 30 s timeout (`rc=124`) |

In healthy mode the same folder returned 13 items: `dead-app` (`img=10`), `dead-app-icon` (`img=11`),
`dead-folder` (`img=10`), and `file00`..`file09` (`img=12`).

Notice why `t:/hang/desktop.ini` appeared first: `shlview.c:2428` (`LVN_GETDISPINFO`) calls
`SHMapPIDLToSystemImageListIndex` -> `PidlToSicIndex` -> `IExtractIconW_fnGetIconLocation`
(`folders.c:302-345`). For a shortcut without an explicit icon location, it calls `IShellLinkW_GetIDList`,
then `SHBindToParent(target)` -> `SHELL32_BindToChild` (`shlfolder.c:262`), which calls
`get_folder_shortcut_target("T:\\hang")` -> `GetPrivateProfileStringW("T:\\hang\\desktop.ini")` on the
UI thread. For a shortcut **with** an explicit icon location (`dead-app-icon.lnk`),
`SIC_GetIconIndex` calls `PrivateExtractIconsW("T:\\hang\\dead-app.exe", ...)` on the UI thread.

### F2. Full audit of folder-window metadata paths

| Area | Source | Blocks on dead target? |
|---|---|---|
| List icons | `shlview.c:2428`, `folders.c:134,182,302`, `iconcache.c:722` | **Yes**: opens `.lnk`, target `desktop.ini`, and target/self `.exe`/`.ico` on the UI thread. |
| Thumbnails / Filmstrip | `shlview.c:469-515` (`make_thumbnail`) | **Yes**: calls `SHMapPIDLToSystemImageListIndex`, `draw_picture`, and `get_folder_shortcut_target` synchronously. |
| Icon cache lock | `iconcache.c:722-745` (`SHELL32_SicCS`) | **Yes (process-wide)**: `SIC_GetIconIndex` and `SIC_ReloadShellIcons` hold `SHELL32_SicCS` across `SIC_ExtractIcons` / `PrivateExtractIconsW`. One dead target stalls every icon lookup in the process. |
| Link loading | `shelllink.c:272,1126` (`ShellLink_UpdatePath`) | Only if the `.lnk` lacks an absolute `sPath` and has `sPathRel` (`GetFileAttributesW`). |
| Attributes | `shlfolder.c:473-517` (`SHELL32_GetItemAttributes`) | Folder/hidden/readonly come from PIDL when non-zero (falls back to `GetFileAttributesW` only if 0). `SFGAO_LINK` is lexical (`.lnk` extension). `SFGAO_COMPRESSED` is unimplemented (masked out). `SFGAO_HASSUBFOLDER` enumerates the child directory synchronously. |
| Type names | `pidl.c:2448`, `shlfolder.c:622` | No: extension + `HKCR` registry only. |
| Sizes | `shfldr_fs.c:1090-1102` (`GetDetailsOf`, `PID_STG_SIZE`) | **Yes for dead-linked files in Details/Tiles**: calls `GetFileAttributesExW` on every file even though size is in the PIDL. Does not follow `.lnk` targets. |
| Info tip | `shlview.c` | No `LVN_GETINFOTIP` / `IQueryInfo` handler exists in `shlview.c`. |
| Status bar & task pane | `src/dlls/wexbrowse/browser_ui.c:954`, `browser_taskpane.c:204,272,688` | Status bar uses list counts only (no I/O). Task pane calls `SHGetFileInfoW` on current folder/selection. |
| Sorting | `shlview.c:1127,1165` | No: compares PIDL fields only; never reads `iImage`. |
| Left folder tree | `dlls/explorerframe/nstc.c:323,375,566` | **Yes when expanded/shown**: calls `SHGetFileInfoW`, `EnumObjects`, and `SFGAO_HASSUBFOLDER` synchronously. |

### F3. Windows shell interfaces (public docs)

- **`IShellIcon::GetIconOf`**: declared in `include/shobjidl.idl:767`; `shfldr_fs.c` does not implement it.
- **`IExtractIconW::GetIconLocation` (`GIL_ASYNC` / `GIL_DEFAULTICON`)**: constants exist in
  `include/shobjidl.idl:1428-1429`. When `GIL_ASYNC` (0x20) is set, a slow extractor returns `E_PENDING`;
  `GIL_DEFAULTICON` (0x40) asks for the generic icon without touching disk. Stock `folders.c:182` ignores both.
- **`IShellTaskScheduler`**: not declared or implemented in Wine.
- **`SHMapIDListToImageListIndexAsync` (SHELL32.148)**: exported in `shell32.spec:140`; stub returning `E_FAIL`
  at `iconcache.c:834`.

### F4. Design (rounds 2 and 3)

1. **Lock-free extraction in `dlls/shell32/iconcache.c`**:
   - Release `SHELL32_SicCS` before calling `SIC_ExtractIcons` / `PrivateExtractIconsW`.
   - Re-acquire `SHELL32_SicCS` and re-search `sic_hdpa` before appending; discard duplicates.
   - Protect `s_shortcut_img_idx` / `shell_imagelists[]` in `SIC_OverlayShortcutImage` (removed duplicate comment).
   - Snapshot entries in `SIC_ReloadShellIcons` and extract outside the lock.
   - Expose `SIC_LookupIconIndex` (cache-only, zero disk I/O) and `SIC_CommitIcons`. Failures are never cached.
2. **Async icon queue in `dlls/shell32/iconasync.c`**:
   - Small fixed pool of up to **4** worker threads for the process (created lazily, pinning `shell32.dll`
     via `GetModuleHandleExW`). Workers exit cleanly after **30 s idle**, decrementing `worker_count`
     atomically under `pool_cs`, calling `CoUninitialize()` and `FreeLibraryAndExitThread()`, and draining
     the thread message queue (`PeekMessageW`) after each job.
   - **Single decision path (no `classify_item_fast()`)**: `icon_async_get_icon()` skips `GetUIObjectOf` for
     registered `ShellEx` icon handlers (queuing them straight to a job) and otherwise calls the parent's
     `IExtractIconW::GetIconLocation` with `GIL_ASYNC`:
     - `S_OK`: resolve from cache or local system module immediately (no table entry, no job), else queue
       an extract-only job with the `GIL_DEFAULTICON` fallback.
     - `E_PENDING`: return `GIL_DEFAULTICON` (or stock icon) and queue a job.
     - Drives, folders, `.lnk`, control panel items, and `"%1"` self-icon files all return `E_PENDING`
       for `GIL_ASYNC` in `dlls/shell32/folders.c`; a `"%1"` file whose icon is in the cache already gets it
       at once.
   - **Somebody always looks at the queue**: a worker that takes a job starts or wakes another one, still
     under the lock, when more jobs wait (`serve_queue_locked()`). `idle_workers` alone does not tell: the
     window queues all its jobs before a woken worker has run.
   - **Place keys & per-place concurrency**: `get_place()` keys by `\\server` (a server that is gone is gone
     with all its shares), first two directory components of `C:`/`Z:` (with trailing `\` for folder targets),
     or drive letter `x:`. Unseen places and late places (a job taking >2 s) allow **1** worker; places that
     have answered allow **2** workers so healthy folders run in parallel (e.g. `C:\Bench`).
   - **Shortcuts (`.lnk`) use two phases**, so a hung target never holds the place of the shortcut's folder or
     ties up more than one worker. The first phase reads only the `.lnk`: the target's path is taken from the
     link's own data, because `SHGetPathFromIDListW()` reads the `desktop.ini` of the target's folder. Targets
     that only have an item list share one place. A shortcut without an item list uses its path; a shortcut to
     a shortcut is not followed, as in `IExtractIconW::GetIconLocation`. Left: a shortcut with nothing but a
     *relative* path asks for its target while it is loaded (`ShellLink_UpdatePath`), under its own folder's place.
   - **Client-owned results & lifetimes**: workers never hold `IShellViewImpl*`, `IShellFolder*`, or
     `hWndList`. Each view owns a client handle `(view_id, gen)` with a `results` list; workers post a
     pointerless `SHV_ICON_READY` (`WM_USER + 0x1114`, `0, 0`) only when `!client->msg_pending`, batching
     multiple ready icons per message; when the message cannot be posted they wait in the list for the next
     one. Unconsumed results are drained and freed on reset/destroy. Matches require
     `(view_id, gen, item_id, pidl)` and redraw via `LVM_REDRAWITEMS` only.
   - Removed unreachable stale-job branch from `pick_next_job_locked()`.
3. **Minimal hooks in `dlls/shell32/shlview.c`**:
   - Register/destroy `icon_view` on create/destroy/release; reset on `ShellView_FillList`.
   - Call `icon_async_get_icon` from `LVN_GETDISPINFO` (`LVIF_IMAGE`, without redundant
     `LVM_GETTOPINDEX`/`LVM_GETCOUNTPERPAGE` checks) and `make_thumbnail`.
   - Handle `SHV_ICON_READY` with `refresh_item_thumbnail()` (`ImageList_Replace` in place + invalidate
     filmstrip preview in Thumbnails/Filmstrip modes).
   - Handle `SHCNE_ASSOCCHANGED` by calling `icon_async_clear_cache()` + `free_thumbnails()` +
     `InvalidateRect`.
   - The tables of icons and thumbnails go by the address of the item's pidl, and the view replaces the pidls
     of all items whenever something in the folder changes. `replace_item_pidl(This, old, new)` serves all
     four places (`LVN_DELETEITEM`, `LV_RenameItem`, `sync_with_folder`, `LVN_ENDLABELEDITW`): same contents,
     only the key changes; other contents (size, date, name), the old picture stays until the new answer is
     there and a thumbnail is drawn again in its place; `NULL`, both are forgotten and the thumbnail's place in
     the image list is used again.
4. **`desktop.ini` locking (`GetPrivateProfileStringW`)**:
   - Round 2 removed `SHELL32_GetIniStringW` and restored `GetPrivateProfileStringW` on all three
     `desktop.ini` reads (`shlfolder.c`, `shfldr_fs.c`).
   - **Dependency**: `copilot/folder-pictures` requires `origin/claude/ini-open-unlocked` (`25362670`,
     `dlls/kernel32/profile.c`: opens profile files outside `PROFILE_CritSect`). That commit was applied
     to `/root/small/tree` for testing only and is not included on `copilot/folder-pictures`.

### F5. What still waits on the UI thread

B392 moves **icon lookup and extraction** off the UI thread. A folder window can still wait on the UI
thread for these unmigrated paths:

* **My Computer with a drive that does not answer** (seen in round 3: the window's thread hangs in a
  file call on the root of the drive). By the code: the group of a drive (`drive_group()` in `shlview.c`, `GetDriveTypeW`), its name (`shfldr_mycomp.c`,
  `GetVolumeInformationW`), its type and sizes (`GetDriveTypeW`, `GetDiskFreeSpaceExW`). Only its icon does not wait.
* **Left folder tree** (`dlls/explorerframe/nstc.c:323,375,566`): synchronous `SHGetFileInfoW`,
  `EnumObjects`, and `SFGAO_HASSUBFOLDER`.
* **Size column** (`dlls/shell32/shfldr_fs.c:1090-1102`, `GetDetailsOf` / `PID_STG_SIZE`): synchronous
  `GetFileAttributesExW` for files in Details/Tiles views.
* **Real thumbnails** (`dlls/shell32/shlview.c:469-515`, `make_thumbnail`): synchronous `draw_picture`,
  `draw_folder_thumbnail`, `get_folder_shortcut_target`, and `PathIsDirectoryW` for image files and folders.
* **Task pane** (`src/dlls/wexbrowse/browser_taskpane.c:204,272,688`): synchronous `SHGetFileInfoW` on
  the current folder and selection.
* **Start menu and toolbars** (`src/dlls/wexshell/startmenu.c:214`, `startmenu_view.c:477`, `toolbars.c:247`): `SHGetFileInfoW` directly. Since programs have their class (B391) this opens the program, so a shortcut without an icon of its own to a program on a share that is gone holds them up.
* Also note a pre-existing stock Wine bug discovered during round-2 testing:
  `SIC_OverlayShortcutImage` (`dlls/shell32/iconcache.c`) clears the alpha channel outside the `16x16`
  shortcut arrow on 32-bpp source icons (`p500: 0xff1eb43c -> 0x001eb43c`, `a0=768 a255=244`), making
  `ImageList_Draw(..., ILD_TRANSPARENT)` hide the base icon of 32-bpp shortcuts.

### F6. Tests and results

`x11-folder-cases.sh` (`BITS=64` or `32`), one process for each case. "Fails on" names code on which the case was
seen to fail: `bee4eb0` development, `7bb919c` round 1, `4147c86` round 2. The list is painted from its last item
to its first, so a dead link that must be first in the queue has the last name.

| Case | What it checks | Fails on |
|---|---|---|
| `healthy-during-hang` | A program and a shortcut get their pictures while a third item's target hangs | `bee4eb0` |
| `same-drive-dead` | A dead folder on the drive of a healthy program; the dead link is first in the queue and has no icon of its own | `7bb919c`, `4147c86` |
| `four-dead` | Four dead places at once; the one that answers gets its picture | `bee4eb0` |
| `close-race` | Ten windows closed while results come. **Asserts nothing except that the program does not crash** | - |
| `special-and-drive` | My Computer and a drive with icons outside `system32` | `7bb919c` |
| `thumbnails` | The general picture is replaced in Thumbnails | `7bb919c` |
| `idle-exit` | Workers end after 30 s, a later job works | `7bb919c` (3 threads left, not 1) |
| `rel-lnk` | A shortcut with only a relative path: the window answers while the target hangs, then its picture comes | `4147c86` (picture), `bee4eb0` (window) |
| `one-idle` | One idle worker that wakes late, a dead link first in the queue, then a good program | `4147c86` |
| `one-server` | Links to four shares of one dead server, then a good program | `4147c86` |
| `no-flash` | Three files are created, a program grows and is renamed; the pictures of a program and a shortcut are looked at after every message and are never the general ones | `4147c86` |
| `thumb-reuse` | Thumbnails: items come and go four times, a picture file changes; every item keeps its own, and the image list does not grow | `4147c86` |
| `reopen` | A program whose icon is in the cache has it in the first moment | `4147c86` |
| `link-to-link` | A shortcut to a shortcut keeps the general icon | `4147c86` |
| `dead-drive` | The icon of a drive that does not answer: `E_PENDING` and the general one, at once. My Computer as a window still hangs, see section F5 | `7bb919c` |

Until round 3 `dead-drive` opened My Computer, but its freeze was limited to a program name that is never
right under Wine, so nothing hung and the case proved nothing. The one late answer that failed it (and sometimes
`rel-lnk`) was the last question, which came when the test itself had stopped answering; both are mended.

Round 3 (Wine `cef97b0`, tree with `origin/claude/ini-open-unlocked`, load average about 20 from other work):

* **`x11-folder-cases.sh`**: all 15 cases pass, 64 and 32 bit.
* **`x11-folder-late.sh`**, 96 DPI: passes, 64 and 32 bit; no timeout, slowest answer 18 ms (64 bit) and 59 ms (32 bit), the
  process ends 132 ms and 97 ms after the close, no hung call on a main thread.
* **Module tests** (the eight of `run-folder-module-tests.sh`): the same numbers and the same failures as in round 2, both widths.
* **2000-file benchmark**, once: `browse_ms=3260`, `first_paint_ms=3260`, `first_own_ms=4120`, `last_change_ms=6154`, `remaining=0`, `himl_count=204`.

Round 2 (`4147c86`):

* **Realistic 2000-file benchmark** (visible 60 first, then scroll batches of 40, under `flock -s /mnt/wsl/wex-timing.lock`):
  - Before (`bee4eb0`, run 1): `browse_ms=4409`, `first_paint_ms=4409`, `init_himl=132`, `first_own_ms=6231`, `himl_count=203`.
  - Before (`bee4eb0`, run 2): `browse_ms=3897`, `first_paint_ms=3897`, `init_himl=132`, `first_own_ms=5316`, `himl_count=203`.
  - After (`4147c86`, run 1): `browse_ms=2957`, `first_paint_ms=2957`, `init_himl=3`, `first_own_ms=4139`, `last_change_ms=5772`, `remaining=0`, `himl_count=204`.
  - After (`4147c86`, run 2): `browse_ms=4443`, `first_paint_ms=4443`, `init_himl=3`, `first_own_ms=5977`, `last_change_ms=8270`, `remaining=0`, `himl_count=204`.
