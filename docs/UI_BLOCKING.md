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

## 4. Design (round 2)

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
       for `GIL_ASYNC` in `dlls/shell32/folders.c`.
   - **Place keys & per-place concurrency**: `get_place()` keys by `\\server\share`, first two directory
     components of `C:`/`Z:` (with trailing `\` for folder targets), or drive letter `x:`. (Note:
     `src/dlls/wexshell/desktop_pictures.c` was not present in `origin/copilot/desktop-io-1272`, so
     `get_place()` was implemented from the specification.) Unseen places and late places (a job taking
     >2 s) allow **1** worker; places that have answered allow **2** workers so healthy folders run in
     parallel (e.g. `C:\Bench`). Shortcuts (`.lnk`) use two phases so a hung target mount never holds the
     source place gate or ties up more than one worker.
   - **Client-owned results & lifetimes**: workers never hold `IShellViewImpl*`, `IShellFolder*`, or
     `hWndList`. Each view owns a client handle `(view_id, gen)` with a `results` list; workers post a
     pointerless `SHV_ICON_READY` (`WM_USER + 0x1114`, `0, 0`) only when `!client->msg_pending`, batching
     multiple ready icons per message. Unconsumed results are drained and freed on reset/destroy. Matches
     require `(view_id, gen, item_id, pidl)` and redraw via `LVM_REDRAWITEMS` only.
   - Removed unreachable stale-job branch from `pick_next_job_locked()`.
3. **Minimal hooks in `dlls/shell32/shlview.c`**:
   - Register/destroy `icon_view` on create/destroy/release; reset on `ShellView_FillList`.
   - Call `icon_async_get_icon` from `LVN_GETDISPINFO` (`LVIF_IMAGE`, without redundant
     `LVM_GETTOPINDEX`/`LVM_GETCOUNTPERPAGE` checks) and `make_thumbnail`.
   - Handle `SHV_ICON_READY` with `refresh_item_thumbnail()` (`ImageList_Replace` in place + invalidate
     filmstrip preview in Thumbnails/Filmstrip modes).
   - Handle `SHCNE_ASSOCCHANGED` by calling `icon_async_clear_cache()` + `free_thumbnails()` +
     `InvalidateRect`.
   - Remove item entries on `LVN_DELETEITEM`, `LV_RenameItem`, `sync_with_folder`, and `LVN_ENDLABELEDITW`.
4. **`desktop.ini` locking (`GetPrivateProfileStringW`)**:
   - Round 2 removed `SHELL32_GetIniStringW` and restored `GetPrivateProfileStringW` on all three
     `desktop.ini` reads (`shlfolder.c`, `shfldr_fs.c`).
   - **Dependency**: `copilot/folder-pictures` requires `origin/claude/ini-open-unlocked` (`25362670`,
     `dlls/kernel32/profile.c`: opens profile files outside `PROFILE_CritSect`). That commit was applied
     to `/root/small/tree` for testing only and is not included on `copilot/folder-pictures`.

## 5. What still waits on the UI thread

B392 moves **icon lookup and extraction** off the UI thread. A folder window can still wait on the UI
thread for these unmigrated paths:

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

## 6. Round-2 results (`x11-folder-late.sh`, `x11-folder-cases.sh`, `x11-folder-bench.sh`)

* **`x11-folder-late.sh`** (with `origin/claude/ini-open-unlocked` in `/root/small/tree`):
  - 96 DPI 64-bit: **PASS**, 0 timeouts (`max_dt` 13–19 ms), close 162 ms, `.txt` icon `11`,
    `dead-app-icon.lnk` `10 -> 12 (ref=12)`, `dead-folder.lnk` `10 -> 13 (ref=13)`, 0 main-thread hits.
  - 96 DPI 32-bit: **PASS**, 0 timeouts (`max_dt` 17–28 ms), close 454 ms, `.txt` icon `11`,
    `dead-app-icon.lnk` `10 -> 12 (ref=12)`, `dead-folder.lnk` `10 -> 13 (ref=13)`, 0 main-thread hits.
  - 120 DPI 64-bit: **PASS**, 0 timeouts (`max_dt` 11–22 ms), close 155 ms, `.txt` icon `11`,
    `dead-app-icon.lnk` `10 -> 12 (ref=12)`, `dead-folder.lnk` `10 -> 13 (ref=13)`, 0 main-thread hits.
* **`x11-folder-cases.sh`** (64-bit): **9/9 PASS** on round 2 (`4147c86`).
  - Failed on `7bb919c` (round 1): `special-and-drive`, `thumbnails`, `dead-drive` (and `idle-exit` kept
    `after_idle=3` threads vs `after_idle=1` on round 2).
  - Failed on `bee4eb0` (`origin/development`): `healthy-during-hang`, `four-dead`, `rel-lnk`, `dead-drive`.
* **Realistic 2000-file benchmark** (visible 60 first, then scroll batches of 40, under `flock -s /mnt/wsl/wex-timing.lock`):
  - Before (`bee4eb0`, run 1): `browse_ms=4409`, `first_paint_ms=4409`, `init_himl=132`, `first_own_ms=6231`, `himl_count=203`.
  - Before (`bee4eb0`, run 2): `browse_ms=3897`, `first_paint_ms=3897`, `init_himl=132`, `first_own_ms=5316`, `himl_count=203`.
  - After (`4147c86`, run 1): `browse_ms=2957`, `first_paint_ms=2957`, `init_himl=3`, `first_own_ms=4139`, `last_change_ms=5772`, `remaining=0`, `himl_count=204`.
  - After (`4147c86`, run 2): `browse_ms=4443`, `first_paint_ms=4443`, `init_himl=3`, `first_own_ms=5977`, `last_change_ms=8270`, `remaining=0`, `himl_count=204`.
