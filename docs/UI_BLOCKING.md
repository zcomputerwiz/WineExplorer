<!-- SPDX-License-Identifier: GPL-2.0-or-later
     Copyright 2026 WineExplorer contributors -->
# Folder window responsiveness: measurement and design

Baseline: WineExplorer `fa490c5c` (`origin/master`), Wine `bee4eb0` (`origin/development`, batch 1272).
All Wine paths below are relative to the Wine tree (`dlls/shell32/...`).

## 1. Measured UI-thread stalls (`scripts/ui-freeze-preload.c`)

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

## 2. Full audit of folder-window metadata paths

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

## 3. Windows shell interfaces (public docs)

- **`IShellIcon::GetIconOf`**: declared in `include/shobjidl.idl:767`; `shfldr_fs.c` does not implement it.
- **`IExtractIconW::GetIconLocation` (`GIL_ASYNC` / `GIL_DEFAULTICON`)**: constants exist in
  `include/shobjidl.idl:1428-1429`. When `GIL_ASYNC` (0x20) is set, a slow extractor returns `E_PENDING`;
  `GIL_DEFAULTICON` (0x40) asks for the generic icon without touching disk. Stock `folders.c:182` ignores both.
- **`IShellTaskScheduler`**: not declared or implemented in Wine.
- **`SHMapIDListToImageListIndexAsync` (SHELL32.148)**: exported in `shell32.spec:140`; stub returning `E_FAIL`
  at `iconcache.c:834`.

## 4. Design (rounds 2 and 3)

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

## 5. What still waits on the UI thread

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
* Also note a pre-existing stock Wine bug discovered during round-2 testing:
  `SIC_OverlayShortcutImage` (`dlls/shell32/iconcache.c`) clears the alpha channel outside the `16x16`
  shortcut arrow on 32-bpp source icons (`p500: 0xff1eb43c -> 0x001eb43c`, `a0=768 a255=244`), making
  `ImageList_Draw(..., ILD_TRANSPARENT)` hide the base icon of 32-bpp shortcuts.

## 6. Tests and results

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
| `dead-drive` | The icon of a drive that does not answer: `E_PENDING` and the general one, at once. My Computer as a window still hangs, see section 5 | `7bb919c` |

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
