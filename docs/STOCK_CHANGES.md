# Changes to stock Wine / third-party code

Convention for experimental items: work that is complete and tested but has no consumer yet stays in the code, switched off.
`WINE_EXPERIMENTAL` turns such items on. It is a list of feature names separated by commas or spaces, compared case-insensitively;
`all` turns every item on, while `none` or an unset variable turns none on. The variable is read when the feature is used, so a
process may set it before then. One helper parses it: `__wine_experimental_enabled(name)` in `include/wine/experimental.h`. Each
experimental entry below names its feature.

## rpcrt4: RpcServerInqCallAttributesW/A and RpcServerInqBindingHandle (WO-A, Wine branch `claude/rpc-call-attributes` 08c53f94 and dde6169d, 2026-12-12)

* `dlls/rpcrt4/rpc_binding.c`, `rpcrt4.spec`, `include/rpcasync.h`, `include/rpcdce.h`: the two exports were stubs
  and `RpcServerInqBindingHandle` (Windows 8) was missing. The header gains the `RPC_CALL_ATTRIBUTES_V1/V2/V3` W and A
  structures, `RPC_QUERY_*`, `RPC_CALL_STATUS_*`, `RpcCallType`, `RpcCallClientLocality` and
  `RPC_CALL_LOCAL_ADDRESS_V1`, laid out as measured (64-bit V1 56, V2 112, V3 120 bytes; 32-bit 36, 84, 92).
* Behaviour, from the host probe (`docs/probe-results/README.md`, second pass; ncalrpc, 64 and 32 bits): the version is
  checked first (1 to 3, else `RPC_S_INVALID_ARG`), then the call (`RPC_S_NO_CALL_ACTIVE` outside one,
  `RPC_S_INVALID_BINDING` for a client binding). The version's fields are always filled: authentication level and service
  (`ncalrpc`: 6 and 10), NullSession, and from version 2 KernelModeCaller 0, ProtocolSequence, CallStatus 0, CallType
  `rctNormal`, OpNum and InterfaceUuid. The names, ClientPID and IsClientLocal are filled only for their flags. Name
  lengths are bytes with the terminating null for both forms; too small is `ERROR_MORE_DATA` with the length and the
  buffer left alone. The client name is `DOMAIN\user` from its token (impersonation; a thread token the server already
  had is put back). `ncalrpc` has no server name (length 0). Unknown flags and `RPC_QUERY_CLIENT_ID` change nothing;
  `RPC_QUERY_CALL_LOCAL_ADDRESS` is `RPC_S_CANNOT_SUPPORT` with nothing filled (Windows gives the same on `ncalrpc`; the
  TCP address is not implemented, FIXME).
* **Only `ncalrpc` is measured.** For other protocol sequences the code fills the same fields by the same rules, and
  `IsClientLocal` is `rcclClientUnknownLocality` (3) for any of them; none of that is checked against Windows yet.
* `dlls/rpcrt4/rpcrt4_main.c`, `rpc_server.c`, `rpc_binding.h`: the server keeps the call's operation number in the
  thread data beside the call handle (`RPCRT4_SetThreadCurrentCallOpNum`), set where the call is dispatched.
* **ClientPID across the session 0 bridge** is the client's real id: it is what `I_RpcBindingInqLocalClientPID`
  gives (the pipe's client process id), and the bridge carries the opener's id, kept only while its block is still
  its server's (R6 step 2), else 0, never another process's id. (This note said 0 until BWO-11, 2026-12-13.)
* Why: WO-A (`docs/WO_RPC_CALL_ATTRIBUTES_AND_CREATION_DESCRIPTORS.md`).
* Test: `dlls/rpcrt4/tests/server.c` `test_RpcServerInqCallAttributes` (an ncalrpc call in each ncalrpc client case):
  versions, every flag, the W and A name lengths and too-small buffers, the local address, untouched fields, OpNum,
  `RpcServerInqBindingHandle` (outside a call 1725 also for a NULL pointer; NULL in a call faults on Windows, so
  that case is not run), and the statuses outside a call and for a client binding. Lab 2553 tests (20 todo, all older),
  no failures of these checks at 64 and 32 bits. On the Windows host the file skips its server part when unelevated (firewall),
  so the Windows side is the probe: its executables give the host's rows under Wine at both widths (README). Other
  protocol sequences are not measured, so the test checks ncalrpc only.

## shell32: the SavedPictures and Camera Roll known folders (BNPAD-37, Wine branch `claude/bnpad37-known-folders` fd6db712 and 04282ce1 on batch 1215's Wine 39c99f30, 2026-12-12)

* `dlls/shell32/shellpath.c`: two more per-user known folders under Pictures (stock: shell32 did not know them, so
  `SHGetKnownFolderPath` failed). Their definitions are what Windows 11 reports at both widths (black-box probe):
  `FOLDERID_SavedPictures` named `SavedPictures`, relative path `Saved Pictures`; `FOLDERID_CameraRoll` named
  `Camera Roll`, relative path `Camera Roll`; parent `FOLDERID_Pictures`, no attributes, no definition flags (so not
  made in advance). Their libraries (`SavedPicturesLibrary`, `CameraRollLibrary`) are not added, like Wine's other
  libraries.
* `dlls/windows.storage/knownfolders.c`: the fallback that built these two paths under Pictures (snip-save entry
  below) is gone; `KnownFolders.SavedPictures` and `CameraRoll` come from shell32.
* Test: `dlls/shell32/tests/shellpath.c`, the known-folder table has both entries (checked against Windows'
  definitions), and `test_pictures_subfolders` checks the paths. `IKnownFolderManager::FolderIdToCsidl` gives
  `E_INVALIDARG` for them on Windows; Wine gives its internal index, as for its other folders without a CSIDL
  (todo_wine). Lab shell32:shellpath 0 failures at both widths (30 more tests, the 2 new todos);
  windows.storage:storage 830 tests, 0 failures, as before. Windows 11: the new checks pass at both widths (6 older
  failures on this Windows build: parsing names of Documents, Downloads, Music, Pictures, Videos, and line 2973).

## server: THREAD_SUSPEND_RESUME implies THREAD_RESUME (B271, Wine branch `claude/thread-resume-access` d715437f, 2026-12-12)

* `server/thread.c` (`thread_map_access`): a thread handle granted `THREAD_SUSPEND_RESUME` is also granted
  `THREAD_RESUME` (0x1000), as `THREAD_QUERY_INFORMATION` and `THREAD_SET_INFORMATION` already brought their limited
  rights. Measured on the Windows 11 host, 64 and 32 bits alike, for an unprotected thread: `OpenThread(0x2)` gives
  0x1002, 0x3 gives 0x1003, `GENERIC_WRITE` 0x21437 (Wine had 0x2, 0x3 and 0x20437); `GENERIC_READ` 0x20848,
  `GENERIC_EXECUTE` 0x121800, `GENERIC_ALL` and `THREAD_ALL_ACCESS` 0x1fffff, every other single right only itself.
  The Thread type's generic mapping stays as it was (`GENERIC_WRITE` 0x20437 there): the right is added after mapping.
  Handles duplicated with the same access or with the right asked again keep it. `THREAD_RESUME` alone resumes but
  does not suspend (`SuspendThread` error 5), which Wine already did (B238).
* The protected-process rules (`server/protection.c`) need no change: they judge the final mapped mask, and every
  target that allows `THREAD_SUSPEND_RESUME` allows `THREAD_RESUME` too (`PP_THREAD_BASE`); the WinSystem row allows
  neither.
* Why: the WO-D measurements showed the difference (B271).
* Test: `dlls/ntdll/tests/om.c` `test_thread_resume_access`. Lab 0 failures at 64 and 32 bits (12 failures at both
  widths without the server change); Windows 11 host: the new checks pass at both widths (two NtCreateKey failures in
  the 32-bit run, older and unrelated). Neighbouring tests: kernel32:thread 0 failures; advapi32:security has the
  same two GetNamedSecurityInfo failures as the unpatched tree.

## server, ntdll: RegFlushKey on a user's hive held by session 0 waits for the write (B273, Wine branch `claude/b273-flush-waits-hive-write` d5e9dab2, 2026-12-12)

* `server/registry.c`, `server/protocol.def` (`flush_key` gains `wait` and the reply `pending`), `dlls/ntdll/unix/registry.c`:
  session 0 holds a user's hive (T4a) and sends it to the user's own server, which writes user.reg. `flush_key` only
  sent it, so RegFlushKey returned before the hive was on disk. Session 0 now counts the saves it sends to the user's
  server and the answers; `flush_key` replies with the save it waits for (also an earlier periodic one that was not
  answered yet), and `NtFlushKey` asks again every 10 ms, for up to 5 s, until it was answered. Done also when the hive
  is no longer held (its server ended). Hives session 0 does not hold for a user are unchanged.
* Why: B273. The classic logon dialog saves the last user and flushes; systemd kills the greeter's whole session, its
  server included, 3 ms after the session starts, so the name was lost whenever the kill came first.
* Test: `scripts/test_sysrun_server.sh` section `s0_hive`, `st_regflushkey_waits_for_the_user_hive_write_64`/`_32`: the
  probe (`system-tier-probe.c hkcuflush`) flushes an HKCU value while the user's server is stopped; user.reg must have
  the value when RegFlushKey returns. Fails on 39c99f30 (the flush returned at once), passes with the change (wexgpo2).

## twinapi.appcore: the clipboard renders data providers when a program asks (Snipping Tool, Wine branch `claude/clipboard-delayed-render` f1361fdf, 686ab5d8 and cb5b4cb0, 2026-12-12)

* `dlls/twinapi.appcore/clipboard_render.c`, `datapackage.c`, `private.h`: on a single-threaded apartment,
  `Clipboard.SetContent` places an OLE data object (`OleSetClipboard`) offering Text, HTML, Bitmap (CF_BITMAP, and through
  it CF_DIB and CF_DIBV5) and PNG (a stream), as Windows does. Nothing is rendered up front: a format a data provider
  gives is asked of the provider only when a program reads it. The provider runs on another thread while the owner
  pumps; a deferral is waited for, for at most 30 seconds. `Clipboard.Flush` calls the remaining providers on the owner
  thread and keeps the data. Bitmap is decoded with WIC into a 32-bit bitmap from `CreateBitmap` (user32 carries no DIB
  section to another process); PNG is the bytes of a stream, while a stream reference gives nothing, as on Windows.
* Windows behaviour the test pins: an owner that exits without `Flush` loses every format, the text given up front too;
  another program's `EmptyClipboard` releases a provider that was never called; a provider asked again is not called a
  second time.
* Why: BNPAD-39. Snipping Tool gives its snip only through data providers, so nothing reached the clipboard.
* Test: `dlls/twinapi.appcore/tests/datatransfer.c` `test_delayed_render`: the offer, each format read from another
  thread, a child process reading CF_DIB and, through `OleGetClipboard`, CF_BITMAP and PNG, the OLE reader's media, a reference that gives nothing, a late deferral,
  `EmptyClipboard`, exit without `Flush`, `Flush`, and (interactive only, over 30 s) a deferral that never completes. Lab
  261 tests and the child's 14, 0 failures at 64 and 32 bits, interactive included. Windows 11 x64 and x86: every new
  check passes (the 30 s case in 32 s); the file's seven older failures are unchanged (see the ClipboardContentOptions
  entry). In the lab a Snipping Tool snip (400x280) is read by another program as CF_DIB and as PNG.

## win32u: GetClipboardData waits 30 seconds for the owner to render (Wine branch `claude/clipboard-delayed-render` 28ee1000 and 69446b95, 2026-12-12)

* `dlls/win32u/clipboard.c`: `WM_RENDERFORMAT` went out without a timeout, so a reader hung for as long as a
  delayed-render owner did not answer. It now waits 30 seconds, then returns NULL with ERROR_TIMEOUT; what the owner sets
  later stays for later readers. When the owner goes away while asked, the reader gets NULL with error 0. The timeout is
  read from the last error, because `send_message_timeout` returns the owner's LRESULT.
* Why: BNPAD-39; a provider that never completes its deferral must not hang the program pasting.
* Test: `dlls/user32/tests/clipboard.c`: the owner in a child process, four cases; the two over 30 seconds only under
  `WINETEST_INTERACTIVE`. Windows 11 64- and 32-bit; lab 55007 tests, 0 failures at both widths, interactive.

## windows.storage: RandomAccessStreamReference.CreateFromStream and InMemoryRandomAccessStream.FlushAsync (Snipping Tool, Wine branch `claude/clipboard-delayed-render` 7dae2664 and 10c58c9e, 2026-12-12)

* `dlls/windows.storage/streams.c`: `CreateFromStream` was a stub; the reference now opens the stream (seeked to 0) as
  an `IRandomAccessStreamWithContentType`, whose content type is the stream's own or empty, as on Windows.
  `InMemoryRandomAccessStream`'s `FlushAsync` returned E_NOTIMPL; it completes at once with TRUE. Snipping Tool flushes
  the stream it encodes its snip into, inside its provider, and gave up on the failure.
* Why: BNPAD-39.
* Test: `dlls/windows.storage/tests/storage.c` `test_RandomAccessStreamReference_stream` (size, position, content type,
  flush); `dlls/shcore/tests/shcore.c`: `IStream_Commit` over such a stream now succeeds (todo_wine removed). Lab storage
  893 tests and shcore 298, 0 failures at both widths; Windows 11 storage 608 tests, 0 failures, x64 and x86.

## twinapi.appcore: ClipboardContentOptions, and weak references for it and DataPackage (Snipping Tool, Wine branch `claude/clipboard-content-options` 475a2dc1, 2026-12-12)

* `dlls/twinapi.appcore/clipboard_options.c` (new), `classes.idl`, `main.c`, `private.h`, `Makefile.in`:
  `Windows.ApplicationModel.DataTransfer.ClipboardContentOptions`, which Snipping Tool passes to
  `Clipboard.SetContentWithOptions` when it copies a snip. Its two flags start TRUE (any nonzero value reads TRUE) and
  its two format lists are one vector each, the same object on every get. Wine has no clipboard history or roaming, so
  they are only kept and read back. The factory is not agile, as on Windows.
* `dlls/twinapi.appcore/weakref.c`, `weakref.h` (new, copied from windows.graphics), `datapackage.c`: DataPackage and
  ClipboardContentOptions answer `IWeakReferenceSource`. Snipping Tool asks the package for one and crashed on NULL.
* Why: BNPAD-34. Without the class, Snipping Tool's copy failed (the snip was still saved).
* Test: `dlls/twinapi.appcore/tests/datatransfer.c` `test_ClipboardContentOptions`: defaults, put/get, the vectors,
  class name, trust, agility, `SetContentWithOptions`, and the weak references of both objects, as on Windows 11. Lab
  117 tests, 0 failures at 64 and 32 bits. On Windows 11 (x64 and x86) the new checks pass; seven older checks in the
  file fail there before and after the change (StandardDataFormats WebLink, HtmlFormatHelper, DataPackage `GetIids`
  count, the Clipboard factory refused to the multithreaded test with 0x8000001d).

## d2d1: the crop effect is drawn (Snipping Tool, Wine branch `claude/snip-save` c47c44da, 8348ddd8 and 96082763, 2026-12-12)

* `dlls/d2d1/effect_render.c`: the CPU effect renderer draws `CLSID_D2D1Crop` and gives its bounds. Each edge of the
  rectangle (context units, scaled to pixels) is rounded to the nearest pixel edge, halves up; a soft border also
  weights the pixels the rectangle cuts by the part inside it, a hard one keeps them whole. Host probe (WARP): whole,
  half and quarter pixel rectangles, both border modes, bounds and pixels.
* Why: Snipping Tool crops its screen capture to the selection with it; the saved snip was transparent.
* Test: `dlls/d2d1/tests/d2d1.c` `test_effect_crop`: the existing bounds checks are no longer todo, and four
  fractional rectangles check bounds and pixels with the probe's values. d2d1 at 64 bits 25808 tests, at 32 bits 25372,
  0 failures (lab, s1184). The whole d2d1 test file is not run on the host (display modes): the probe is the oracle,
  and its source is in the test's comment (96082763).

## windowscodecs: IWICImagingFactory2::CreateImageEncoder (Snipping Tool, Wine branch `claude/snip-save` 7c0db2b0 and e1c41af3, 2026-12-12)

* `dlls/windowscodecs/imageencoder.c` (new), `imgfactory.c`, `wincodecs_private.h`, `Makefile.in`: the image
  encoder draws the Direct2D image on the caller's device into a 32bpp premultiplied BGRA target (the
  `WICImageParameters` area, else the bitmap's pixels, else the image's local bounds), reads it back and writes it to
  the frame with `WriteSource` (`WriteFrameThumbnail`/`WriteThumbnail` with `SetThumbnail`). It was a stub
  (E_NOTIMPL).
* Why: Snipping Tool encodes its snips this way; the screenshot file stayed empty.
* Test: `dlls/windowscodecs/tests/imageencoder.c` (new): a Direct2D bitmap encoded to PNG whole and through
  parameters, decoded and compared pixel by pixel, and the argument checks; 59 tests, 0 failures, on Windows 11 and in
  the lab at 64 and 32 bits.

## shcore: CreateStreamOverRandomAccessStream (Snipping Tool, Wine branch `claude/snip-save` 34693213 and 84b9372c, 2026-12-12)

* `dlls/shcore/rastream.c` (new), `main.c`, `shcore.spec`, `Makefile.in`, `include/shcore.h`: an `IStream` over a
  `Windows.Storage.Streams.IRandomAccessStream`. Each call waits for the stream's asynchronous call; reads and writes
  go through a buffer over the caller's memory. As on Windows the `IStream` has its own position, starting at 0, and
  leaves the stream's position where it was; `Clone` gives another `IStream` over the same stream.
* Why: Snipping Tool hands WIC an `IStream` over the file it saves to; the export was missing and the process aborted.
* Test: `dlls/shcore/tests/shcore.c` `test_CreateStreamOverRandomAccessStream` (over an `InMemoryRandomAccessStream`):
  reads, writes, seeks, the stream's position, `Stat`, `SetSize`, `Commit`, `Clone`. shcore 298 tests at 64 and 32
  bits: Windows 11 0 new failures (line 382 fails there before this change too), lab 0 failures with `Commit` todo_wine
  (Wine's `InMemoryRandomAccessStream` has no `FlushAsync`, BNPAD-36). A NULL stream crashes on Windows: not tested.

## combase: RoTransformError and RoTransformErrorW (Snipping Tool, Wine branch `claude/storage-access-cache` 427ef8d3 and 4bc818ce, 2026-12-12)

* `dlls/combase/roapi.c`, `combase.spec`, `include/roerrorapi.h`: the exports were missing, so the process aborted.
  They return TRUE when the error changes and FALSE when it does not, as on Windows; Windows also sets the error
  information, which Wine does not keep (FIXME).
* Test: `dlls/combase/tests/roapi.c` `test_RoTransformError`: return values, and the error information as todo_wine.
  roapi on Windows 11 1509 tests, in the lab 754 tests (20 todo), 0 failures at 64 and 32 bits.

## windows.storage: Windows.Storage.AccessCache (Snipping Tool, Wine branch `claude/storage-access-cache` d87d9ba9, 10e199a5 and a26344a4, 2026-12-12)

* `dlls/windows.storage/accesscache.c` (new), `classes.idl`, `main.c`, `private.h`, `folder.c`, `Makefile.in`;
  `include/windows.storage.accesscache.idl` (new), `include/Makefile.in`: `StorageApplicationPermissions` with the
  `FutureAccessList` (1000 items) and the `MostRecentlyUsedList` (25 items, newest first, one entry per item), kept in
  `HKCU\Software\Wine\AccessCache\<package family>\<list>\<token>` (values Path, Metadata, Time). A token that is not
  in the list is E_INVALIDARG for `Remove` and the `Get*Async` calls, as on Windows. `wineboot -u` registers the class.
* Why: Snipping Tool fail-fasted when the class was missing after a snip.
* Deviation: without package identity Windows refuses to change or read the lists (E_INVALIDARG); Wine keeps them
  under the family `unpackaged` (todo_wine, BNPAD-36).
* Test: `dlls/windows.storage/tests/storage.c` `test_AccessCache`: add, get by token (item and folder), entries,
  remove, an unknown token, the most recently used list's order and limits. Run on Windows 11 with package identity
  (a full-trust test package signed with the oracle certificate) and without, at 64 and 32 bits.

## windows.storage: IStorageItem2 and publisher cache folders (UWP, Wine branch `claude/storage-item2` f231866e, 2026-12-15)

* `include/windows.storage.idl`: `IStorageItem2`, listed on `StorageFile` and `StorageFolder`.
  `dlls/windows.storage/folder.c`: `GetParentAsync` (null above the package's own folders and publisher cache folders
  for a packaged program, as on Windows 11) and `IsEqual`.
* `dlls/windows.storage.applicationdata/applicationdata.c`, `Makefile.in` (delay-imports `shlwapi` and `xmllite`):
  `GetPublisherCacheFolder` and `ClearPublisherCacheFolderAsync`; the manifest's declared folders are made at their
  first use (deviation: Windows makes them at the install).
* `dlls/windows.applicationmodel/package.c`: `Package.InstalledLocation` is a `Windows.Storage` folder, with the old
  minimal folder as the fallback.
* Fix: the completed `IAsyncAction` of `windows.storage.applicationdata` declared `GetResults` with an extra argument
  (since U1.4), which corrupted the 32-bit stack; the vtable casts that hid it are removed.
* Test: `dlls/windows.storage/tests/storage.c` `test_StorageItem2` (unpackaged); windows.storage 985,
  windows.storage.applicationdata 63, 0 failures at 64 and 32 bits. `tests/uwp/u1_1` mode storage: 107 checks, the
  same on Windows 11 and Wine at both widths.

## windows.storage: file, folder and item queries (UWP, Wine branch `claude/storage-queries` f45eb0da and 39ceecaa, 2026-12-15)

* `include/windows.storage.idl`: the `Windows.Storage.Search` namespace (`QueryOptions` and its factory,
  `IQueryOptionsWithProviderFilter`, `IStorageFolderQueryOperations`, the three query results, their enums and
  `SortEntry`), listed on `StorageFolder`. `SortEntryVector` stays out as a runtime class: widl's winmd writer crashes
  on a runtime class whose default interface is a generic of a struct. `include/windows.storage.fileproperties.idl`:
  `PropertyPrefetchOptions`, `ThumbnailMode`, `ThumbnailOptions`.
* `dlls/windows.storage/query.c` (new), `folder.c`, `async.c`, `classes.idl`, `main.c`, `Makefile.in`: the folder's
  query operations, `QueryOptions` and the results. There is no indexer: a query lists the folder each time it is read;
  what needs the indexer or sorts by other properties than name, size, date modified and search rank fails with
  `0x80070057` when read, as on Windows 11 for a folder that is not indexed. `ContentsChanged` uses a change
  notification on a thread of the result, which does not keep the result alive (a released result raises it no more
  and releases its handlers, as on Windows 11). `SaveToString`/`LoadFromString` are stubs; the prefetch settings do
  nothing.
* Test: `dlls/windows.storage/tests/storage.c` `test_StorageQueries` (unpackaged); windows.storage 1115 on Wine, 830 on
  Windows 11, 0 failures at 64 and 32 bits. `tests/uwp/u1_1` mode storage: 147 checks, the same on Windows 11 and
  Wine at both widths.

## windows.storage: thumbnails (UWP, Wine branch `claude/storage-thumbnails` 97e05bff and be0bd8bb, 2026-12-15)

* `include/windows.storage.fileproperties.idl`: `ThumbnailType`, `IThumbnailProperties`, `StorageItemThumbnail`.
* `dlls/windows.storage/thumbnail.c` (new), `folder.c`, `async.c`, `private.h`, `Makefile.in` (imports user32 and
  gdi32): `GetThumbnailAsync` of files and folders. The thumbnail is a read-only stream of a 32-bit BMP laid out as
  on Windows 11: the item's icon from the shell's image lists, or for a picture a copy scaled with WIC. Default sizes
  per mode, the 1600 limit, null for folders in the pictures and videos views and for unreadable pictures, and the
  `0x80070057` cases follow Windows 11; a packaged process gets those from the operation, an unpackaged one from the
  call. There is no thumbnail cache.
* Test: `dlls/windows.storage/tests/storage.c` `test_StorageItemThumbnail`; windows.storage 1497 on Wine, 1212 on
  Windows 11, 0 failures at 64 and 32 bits. `tests/uwp/u1_1` mode storage: 156 checks, the same on Windows 11 and
  Wine at both widths.

## windows.storage: file and folder pickers (UWP, Wine branch `claude/storage-pickers` 3317174e and the follow-up below, 2026-12-15)

* `include/windows.storage.pickers.idl` (new), `include/Makefile.in`: `PickerLocationId`, `PickerViewMode`,
  `IFileOpenPicker`, `IFileSavePicker`, `IFolderPicker` and their runtime classes. `include/shobjidl.idl`:
  `IInitializeWithWindow`, which desktop programs use to give a picker its owner window.
* `dlls/windows.storage/pickers.c` (new), `folder.c` (`storage_file_from_path`), `main.c`, `classes.idl`,
  `private.h`, `Makefile.in`: `FileOpenPicker` (single and multiple), `FileSavePicker` and `FolderPicker` show the
  shell's file dialog (comdlg32's `IFileOpenDialog`/`IFileSaveDialog`) on a thread of their own, started from the
  thread pool after the pick call has returned (the call never waits for the dialog), owned by the
  `IInitializeWithWindow` window or else the calling thread's `CoreWindow`. With no owner the operation fails with
  `0x80070578`, as on Windows. A save pick creates the chosen file and adds the chosen type's first extension. The
  file type filter (`FileExtensionVector`) and the save choices (`FilePickerFileTypesOrderedMap`: appends on every
  insert, not iterable, `GetView` E_NOTIMPL, not agile) check values as Windows 11 26300 does. Not done: the
  settings identifier (remembered folder per identifier), `ViewMode` (no thumbnail view in the dialog), the
  `ContinuationData`/`FileOpenPickerUI` broker classes.
* Test: `dlls/windows.storage/tests/storage.c` `test_Pickers` drives the dialogs from a thread (cancel, open, a
  typed path past the filter, multiple, save with and without an extension, folder). A pick that does not end
  within 10 s fails, is cancelled and its dialog closed, and the other picks are skipped: with dialogs that are never
  answered the test ends in about 15 s. windows.storage 1715 on Wine, 1430 on Windows 11, 0 failures at 64 and 32 bits (on Windows 11 a typed folder path only navigates, accepted as
  `broken`). `tests/uwp/u1_1` mode storage: 172 checks, the same on Windows 11 and Wine at both widths.

## windows.storage: KnownFolders and FileRandomAccessStream's statics (Snipping Tool, Wine branch `claude/storage-access-cache` 2e0e5222, 10e199a5 and a26344a4, 2026-12-12)

* `dlls/windows.storage/knownfolders.c` (new), `folder.c`, `async.c`, `classes.idl`, `main.c`; `include/windows.storage.idl`
  (`StorageOpenOptions`, `FileOpenDisposition`, `IFileRandomAccessStreamStatics`, `FileRandomAccessStream`):
  `KnownFolders` (statics 1 to 4, CameraRoll, Playlists, SavedPictures) gives the shell's known folders, made when
  missing; Saved Pictures and Camera Roll are made under Pictures when shell32 does not know them (Wine's shell32 has
  neither, BNPAD-37). `RequestAccessAsync` answers Allowed. `FileRandomAccessStream`'s statics open files as random
  access streams or transactions; `OpenAsync` opens existing files only, for writing too, as on Windows.
  `wineboot -u` registers both classes.
* Deviation: the pictures library (the property and `GetFolderAsync`) is a library folder without a path on Windows;
  Wine gives the Pictures folder (todo_wine, BNPAD-36).
* Why: Snipping Tool saves to `KnownFolders` Pictures\Screenshots through `FileRandomAccessStream`.
* Test: `test_KnownFolders` (PicturesLibrary, SavedPictures, RequestAccessAsync, GetFolderAsync) and
  `test_FileRandomAccessStream` (missing files, the dispositions, read-only and read/write streams, sizes). storage at
  64 and 32 bits: lab 830 tests (3 todo), 0 failures; Windows 11 without identity 545 tests, 0 failures; with identity
  607 tests, 2 failures in the older `test_StorageFolder` (lines 865 and 1103, BNPAD-36), none in the new tests.

## ntdll: RtlGetDeviceFamilyInfoEnum reports the OS version (UWP, Wine branch `claude/device-family-version` bbcf6133, 2026-12-10)

* `dlls/ntdll/rtl.c`: the version was 0; it is now major.minor.build.revision, 16 bits each, from the PEB and the
  `UBR` value under `HKLM\Software\Microsoft\Windows NT\CurrentVersion`, as Windows packs it (host probe:
  10.0.26300.10248, family 3 desktop, form 0 unknown, also with family and form NULL). The stub's FIXME is a TRACE.
* Why: Snipping Tool compares the version against a minimum build and collapsed its text-actions button with 0.
* Test: `dlls/ntdll/tests/rtl.c` checks the version against `RtlGetVersion` and a call with only the version; the rtl
  test passes at 64 and 32 bits.

## wined3d: client threads block on the command stream instead of yielding in a loop (BNPAD-17, Wine branch `claude/wined3d-cs-block` 0f6df4a2, 2026-12-10)

* `dlls/wined3d/cs.c`, `wined3d_private.h`: `wined3d_cs_mt_finish` and `wined3d_resource_wait_idle` keep their 200
  spins, then call `wined3d_cs_wait_tail`: the thread registers in `cs->client_waiters` and blocks with
  `RtlWaitOnAddress` on the queue's tail. The CS wakes registered clients (`RtlWakeAddressAll`) after every tail
  change while any are registered (a barrier on both sides), and always when it stops (teardown). The wait has a
  100 ms safety timeout and is repeated; a timeout with a moved tail would be a missed wake and is reported with ERR.
  wined3d has no device-loss state that stops the CS, so the tail keeps moving and waiters keep being woken.
* `WINE_D3D_CS_CLIENT_YIELD=1` (`wined3d_main.c`) restores the yield loop (`NtDelayExecution(0)` = `NtYieldExecution`).
* Why: the yield loop never blocked; on 2 CPUs a waiting thread took CPU from the command stream. Notepad on 2 CPUs,
  first frame to text, median of 11 interleaved launches: 150 ms against 180 ms (8 CPUs: 150 against 150). In the
  perf launches the yield-loop samples between frame and text fell from 112-121 to 5-10.
* Tests: d3d11 and d2d1 pass at 64 and 32 bits in both modes, with no missed wakes. The d3d11 run has one command
  that holds the CS for about 0.6 s (after the atomics tests): the waiter re-waits on the timeout.

## wined3d: a cheaper CPU DirectComposition compositor (F, `DCOMP_SURFACE_FRAMES.md`, Wine branch `claude/dcomp-cpu-fast` 4ce52880, 2026-12-10)

* Files: `dlls/wined3d/swapchain.c`, `dlls/dcomp/tests/dcomp.c`.
* What changed: inline `fminf`/`fmaxf` helpers that give ucrtbase's results (NaN and signed zeros included) replace
  the library calls in `dcomp_render_pixel`, `dcomp_pixel_needs_aa` and the output packing. A per-row mask
  (`dcomp_aa_row_mask`) built from each soft layer's inverse transform limits the antialiasing test to the x ranges
  near a frame or clip edge (padded by 2 px; any non-finite value marks the whole row). Pixels in the mask get the
  unchanged test. `+dcomplayers` traces a hash of each composite.
* Off switch: `WINE_DCOMP_CPU_FAST=0` restores the old path.
* Why: the compositor was the busiest command-stream work in Notepad's startup; most of it was the per-pixel test and
  the calls into ucrtbase. Composition CPU per launch on 2 CPUs: about 72 ms against 315-345 ms. Tab strip to text,
  median of 11 interleaved launches: 2 CPUs 180 against 255 ms, 8 CPUs 150 against 160 ms.
* Tests: `test_cpu_composition_fast`, a rotated, rounded-clip, soft-border visual, composes to the same screen hash in
  a child with `WINE_DCOMP_CPU_FAST=0`. dcomp tests 0 failures at 64 and 32 bits with F on and off; the
  `+dcomplayers` hash sets of the whole dcomp run are the same with F on and off.

## d2d1: shape shaders compiled once per process (E, `DCOMP_SURFACE_FRAMES.md`, Wine branch `claude/d2d-shader-cache` 3dde584d, 2026-12-09)

* Files: `dlls/d2d1/device.c` (`d2d_device_init`, the cache), `d2d1_private.h`, `factory.c` (freed at DLL detach),
  `tests/d2d1.c`.
* What changed: the five shape vertex shaders and the pixel shader are compiled into a process-wide cache, one slot
  per shader, filled under an `INIT_ONCE` (a second device on another thread waits for the first one's result). The
  key is the whole compile input (source pointer, size and FNV-1a hash, entry point, profile, flags), checked on every
  use. A failed compile is not cached; the device compiles directly and reports the error.
* Off switch: `WINE_D2D_NO_SHADER_CACHE=1`.
* Why: every D2D device compiled the same HLSL with `D3DCompile`, about 24 ms each on U1; Notepad creates three, one
  inside the editor's first paint.
* Tests: two devices created at once on two threads draw identical pixels. d2d1 tests 0 failures at 64 and 32 bits
  with the cache on and off. The d2d1 test file with hundreds of devices: 13.0-16.9 s with the cache, 25.2-47.7 s
  without.

## wined3d, dxgi: composition scenes published without draining the command stream (C, `DCOMP_SURFACE_FRAMES.md`, Wine branch `claude/dcomp-scene-publish` da8d5dc1, 2026-12-09)

* Files: `dlls/wined3d/swapchain.c`, `wined3d_private.h`, `include/wine/wined3d.h`, `dlls/dxgi/swapchain.c`,
  `dlls/dcomp/tests/dcomp.c`.
* What changed: a Commit drained the command stream three times (prepare, publish, and after the clear-only present).
  The scene is now published in queue order: a queued callback (`dcomp_scene_apply`) swaps the command stream's scene
  and puts the old one on a retired list, which only a thread holding `wined3d_mutex` releases
  (`dcomp_scene_collect`), so textures are destroyed in queue order. The application side keeps its own view
  (`app_scene`, `app_surface`, `app_background`); its frame pointers are kept alive by the latest published scene.
  At most two scenes per swap chain wait besides the one shown (`DCOMP_MAX_PENDING_SCENES`); beyond that, or when dxgi
  would refill a frame a queued scene still holds, the committing thread waits for the command stream to take one
  scene, not for the whole queue. A producer's frame is published with a release store and read with an acquire load.
  A revoke publishes an empty scene first. Allocation and resize keep their drains. New private counters
  `scene_drains`, `scene_waits`.
* Off switch: `WINE_DCOMP_DRAIN=1` restores the three drains.
* Why: on software GL each drain cost the whole queue; Notepad's UI and compositor threads waited about 250 ms between
  the tab strip and the text. Tab strip to text, 10 launches each: median 370 → 180 ms.
* Tests: dcomp, no drain per Commit after warm-up (`scene_drains`); a stress context of 200 Commits with draws on
  another thread and a revoke halfway, at 64 and 32 bits, also under `warn+heap` (about 186 queue-bound waits in 200
  Commits); releasing a swap chain with Commits still queued. In batch 1199 (Wine 29c83fa2).

## dcomp, dxgi, wined3d: composition surfaces as GPU snapshots, copied only when drawn (B+A, `DCOMP_SURFACE_FRAMES.md`, Wine branch `claude/dcomp-surface-snapshots` a42b1584, 2026-12-09)

* Files: `dlls/dcomp/device.c` (draw generation per surface, `IWineDCompSurface::get_generation`),
  `dlls/dxgi/swapchain.c`, `resource.c`, `dxgi_private.h`, `include/wine/winedxgi.idl`, `dlls/wined3d/swapchain.c`
  (`wined3d_dcomp_frame_create_from_texture`), `wined3d.spec`, `wined3d_private.h`, `include/wine/wined3d.h`,
  `dlls/dcomp/tests/dcomp.c`.
* What changed: every Commit read every composition surface back with a blocking `Map(READ)`. A surface on the
  producer's device is now copied on the device's command stream, behind the draw it ended, and an unchanged surface
  reuses its copy: dcomp counts each surface's draws (BeginDraw, EndDraw, Scroll, Resize, Trim) under the device lock
  Commit holds, and dxgi keeps at most two frames per surface of the scene (memory bound: twice the scene's surface
  sizes). Entries of surfaces that left the scene are dropped at the next prepare; all are dropped on revoke or
  swap-chain release. Surfaces of another device keep the readback (logged once). New private counters
  `surface_snapshots`, `surface_reuses`, `surface_map_readbacks`, `surface_downloads`.
* Off switch: none. Surfaces of another device take the old readback path.
* Why: the readbacks made the committing threads wait for the renderer at every Commit (Notepad: about 300 ms of such
  waits between the tab strip and the text). On its own B+A moved the wait into the command-stream drains (median 410
  against 415 ms); C removes those.
* Tests: dcomp `test_surface_snapshots` (snapshots for drawn surfaces and reuses for unchanged ones, by the
  counters, and the screen after each Commit) and its thread context. Batch 1198 (Wine development adf3de0e): dcomp, d3d11, d3d10core and d2d1
  0 failures at 64 and 32 bits; dxgi at its baseline (67).

## d2d1: a spare device created in the background, on by default (`D2D_DC_SPARE.md`, Wine branch `claude/d2d-dc-spare` 90631efd + 0c551bcf, 2026-12-10)

* Files: `dlls/d2d1/factory.c`.
* What changed: with `WINE_EXPERIMENTAL=d2ddcspare`, the process's first `D2D1CreateFactory` submits one thread-pool
  callback that creates the D3D10.1 device a factory makes for its DC, HWND and WIC render targets. The first factory
  that needs such a device takes the spare (`InterlockedExchangePointer`); if it is not ready, the factory creates its
  own device as before and never waits. An unused spare is released when d2d1 is unloaded by FreeLibrary; at process
  exit it is left to the teardown, like the shader cache.
* Off switch: off by default; only the experimental flag turns it on.
* Why: device creation on the application's thread delayed Notepad's editor text. Notepad, first frame to text,
  median of 11 interleaved launches: 2 CPUs 110 against 170 ms, 8 CPUs 130 against 160 ms.
* Cost: about 170 MB resident in a process that creates a factory but no factory-device target (the spare is never
  used); about 20 MB more when a target is created before the spare is ready (two devices). Not for default-on
  without a guard.
* Tests: d2d1 tests 0 failures at 64 and 32 bits with the flag on and off; a probe for the memory cost and for the
  no-wait fallback (`D2D_DC_SPARE.md`).
* Window guard (Wine `claude/d2d-dc-spare-guard` 8dbf3be6, 2026-12-10): the spare is armed only when the creating
  thread owns a window or the process has a top-level window; a later factory checks again. A console process with a
  factory stays at 26 MB with the flag on (195 MB before). Windowed processes that never make a factory-device target
  still pay the GL stack (about 170 MB), so default-on stays undecided.
* Default-on (Wine `claude/d2ddcspare-default-on` aa47ac51 on 8dbf3be6, batch 1202; owner decision 2026-12-10): the
  spare is on without any variable; `WINE_D2D_NO_DC_SPARE=1` (any value but empty or `0`) turns it off, as
  `WINE_D3D_CS_CLIENT_YIELD=1` does for BNPAD-17; `WINE_EXPERIMENTAL=d2ddcspare` is no longer read, so the item is no
  longer experimental and the bullets above that say "with the flag" now describe the default. Grounds (survey in
  `D2D_DC_SPARE.md`): about 19 MB for a windowed program that never takes the spare (Paint: its own Direct3D already
  loads GL), against Notepad's first text 140 instead of 260 ms on 2 CPUs; the 170 MB case (windowed, no Direct3D of
  its own) was not found. d2d1 tests 0 failures at 64 and 32 bits.

## wined3d: SetLayeredWindowAttributes alpha on a child DirectComposition target without a redirection bitmap applies to the whole tree (BNPAD-20; Wine branch `claude/bnpad20-child-alpha` ae57f7b7, on BNPAD-19's 1ed563dc, 2026-12-10)

* Why: Windows multiplies the tree of such a child by its window alpha, over the parent (host probe,
  `DCOMP_GPU_SCENE.md`); nothing on X composes a child window's alpha, and Wine drew the tree unchanged over black.
* `dlls/wined3d/swapchain.c`: `dcomp_window_layered` no longer counts a `WS_CHILD` `NOREDIRECTIONBITMAP | LAYERED`
  target with an alpha and no colour key as layered, so it takes its parent's pixels as underlay like a plain one.
  `dcomp_scene_publish` reads the alpha once per Commit (`dcomp_child_window_alpha`) and wraps the scene in an
  isolated (LAYER) root layer at that opacity (`dcomp_scene_apply_window_alpha`); a scene already at the 128-layer
  limit puts it on its top-level layers instead, the same unless they overlap. Top-level layered targets and colour
  keys are unchanged. As for 3a, an alpha change after the last Commit is seen at the next Commit.
* Such a scene of several layers goes to the CPU compositor (GPU route reason 5, group), as other isolated groups do.
* `dlls/dcomp/tests/dcomp.c`: the alpha-128 case of `test_gpu_scene_layered` loses its todo_wine (reason 5). Tested
  on U1 (s1184, with BNPAD-19 applied): dcomp tests at both widths, GPU route on and off, 0 failures, 4 todo; the GPU
  and CPU comparisons of `test_gpu_scene` still differ by 0 pixels.

## win32u, winex11: a layered child without a redirection bitmap shows no UpdateLayeredWindow bitmap while it is a DirectComposition target (BNPAD-19; Wine branch `claude/bnpad19-ulw-target` 1ed563dc (fix 396599d3, review nit 1ed563dc) + test a46ce6eb, on 3a 06351d91, 2026-12-10)

* Why: Windows shows only the composition tree on such a target, whether UpdateLayeredWindow came before the target or
  after the Commit (host probe, `DCOMP_GPU_SCENE.md`). In Wine, UpdateLayeredWindow gives a layered child a layered
  surface and, in winex11, an X window of its own over its top-level window, where the composition is drawn: the
  bitmap covered the tree.
* `dlls/win32u/window.c`: while a `WS_CHILD` window with `WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED` has a target
  (dcomp's `__wine_dcomp_underlay_top`/`_bottom` property), `get_window_surface` gives it no surface of its own, as
  a plain child, and UpdateLayeredWindow returns TRUE without drawing. Setting or removing one of those properties
  on such a window runs `update_window_state` (from SetProp/RemoveProp, beside the existing underlay hook), which
  then keeps the old layered bits off the parent's surface. After the target goes, the next UpdateLayeredWindow
  shows its bitmap again; the earlier one is not kept (Windows was not probed for that).
* `dlls/winex11.drv/window.c`: `X11DRV_WindowPosChanged` destroys the X window of such a (layered, as in win32u) child once it has no
  surface and is a target, and resets its visual and layered state, so a later UpdateLayeredWindow creates it anew.
* Only those windows change; other layered windows and children take the same paths as before.
* `dlls/dcomp/tests/dcomp.c`: `test_gpu_scene_layered` gains UpdateLayeredWindow after the first Commit (it already
  showed the tree), and both UpdateLayeredWindow cases lose their todo_wine. Tested on U1 (s1184, shipped win32u
  files with the change applied): dcomp tests at both widths, GPU route on and off, 0 failures, 7 todo (BNPAD-20).

## wined3d: the narrow GPU route reads the layered style once per Commit (Wine branch `claude/dcomp-narrow-layered` 38b88be5, on cb3ece0f, 2026-12-10)

* `dlls/wined3d/swapchain.c`, `wined3d_private.h`: `dcomp_gpu_scene` takes the target's `WS_EX_LAYERED` flag that
  `dcomp_scene_publish` reads once per Commit (`app_layered` on the application side, `dcomp_target_layered` on the
  CS) instead of calling `GetWindowLongW` on every present and CS pass. A window that turns layered without a later
  Commit keeps the route until the next Commit, the limit D-GPU 1a accepted. `+dcomplayers` names why the route
  refuses a scene and whether a bound present keeps its frame on the GPU (the D-GPU 1c diagnosis, folded in).
  Tested on U1 (s1184): dcomp tests at both widths, GPU route on and off, 0 failures; Chromium's refusals unchanged.

## wined3d: a layered DirectComposition target without a redirection bitmap counts as plain unless SetLayeredWindowAttributes applies (D-GPU 3a, BNPAD-18; Wine branch `claude/dcomp-gpu-noredir-layered` d1988811 + test 323a1a40, on 38b88be5, 2026-12-10)

* `dlls/wined3d/swapchain.c`: `dcomp_window_layered`, read once per Commit in `dcomp_scene_publish`, treats a
  `WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED` target as plain unless SetLayeredWindowAttributes set a colour key or an
  alpha below 255 (the server's layered info, which UpdateLayeredWindow never sets). It decides both the GPU scene
  routes (Chromium's DirectComposition child now qualifies) and the CPU path's underlay.
* CPU-path pixels change too, also with the GPU route off: such a target now takes its parent's pixels as its
  underlay, as a plain `NOREDIRECTIONBITMAP` child does, instead of black. Windows does the same (host probe,
  `DCOMP_GPU_SCENE.md`). An SLWA call after the last Commit is seen at the next Commit.
* `dlls/dcomp/tests/dcomp.c`: `test_gpu_scene_layered`, four cases (none, ULW, alpha 128, alpha 255) with pixel and
  reason checks; the ULW (BNPAD-19) and alpha-128 (BNPAD-20) pixels are todo_wine. Tested on U1 (s1184): dcomp tests at
  both widths, GPU route on and off, 0 failures.

## dcomp: the visual's X/Y offsets use the shared float-property helpers (COMPOSITOR_REVIEW C1, Wine branch `claude/dcomp-animated-float` cb3ece0f, on C4, 2026-12-10)

* `dlls/dcomp/device.c`: SetOffsetX/Y and their animation setters use `dcomp_visual_set_float(_animation)`, Commit
  samples the offsets with `dcomp_sample_animation` (same expression, bit-identical), and the clip's sampling wrapper
  goes; -70 lines, no behaviour change. Tested on U1 (s1184): dcomp tests at both widths, GPU route on and off,
  0 failures.

## dcomp: the private surface interface uses the surface's own methods (COMPOSITOR_REVIEW C4, Wine branch `claude/dcomp-surface-vtbl` 6c083f9b, on C3a, 2026-12-10)

* `dlls/dcomp/device.c`: the private `IDCompositionSurfaceUnknown` vtable's first eight slots take `IDCompositionSurface`
  (the surface hands out one pointer for both) and hold the `dcomp_surface_*` methods; the eight forwarders go, -49
  lines, no behaviour change. Tested on U1 (s1184): dcomp tests at both widths, GPU route on and off, 0 failures.

## dcomp: helpers for the world matrix product and the surface behind a content (COMPOSITOR_REVIEW C3a, Wine branch `claude/dcomp-one-walk` d8f35f3b, on C5, 2026-12-10)

* `dlls/dcomp/device.c`: `dcomp_matrix_multiply` replaces three copies of the 3x2 product (same expressions, so
  bit-identical) and `dcomp_content_surface` four surface lookups; no behaviour change. Tested as C4.

## dcomp: one macro for the lock-and-call wrappers (COMPOSITOR_REVIEW C5, Wine branch `claude/dcomp-inline-locked` ec0f96c7, on C2, 2026-12-10)

* `dlls/dcomp/device.c`: `DCOMP_LOCKED_METHOD` generates the twelve methods (eleven of `IDCompositionVisual2`,
  `IDCompositionTarget::SetRoot`) that took the device lock around their `_locked` body; -91 lines, no behaviour change.
  Tested on U1 (s1184): dcomp tests at both widths with the GPU route on and off, 0 failures.

## dcomp, dxgi, wined3d: the scene binding split into prepare, activate and revoke (COMPOSITOR_REVIEW C2, Wine branch `claude/dcomp-scene-iface` ffb48ca6, on D-GPU 1a, 2026-12-10)

* `include/wine/winedxgi.idl`: `IWineDCompSwapChain` has `prepare_scene(scene)` (NULL drops a prepared scene),
  `activate_scene(target)` and `revoke_scene()` instead of `set_target_scene(target, scene)` and
  `prepare_target_scene(target, scene)`: the window was already in the scene, and activation took a scene it never read.
* `dlls/wined3d/swapchain.c`, `wined3d.spec`, `include/wine/wined3d.h`: `wined3d_swapchain_prepare_target_scene`,
  `wined3d_swapchain_activate_target_scene` and `wined3d_swapchain_revoke_target_scene` replace
  `wined3d_swapchain_set_target_scene(swapchain, scene, prepare)`; one static helper keeps the old body.
* `dlls/dxgi/swapchain.c`, `dlls/dcomp/device.c`: the callers. No behaviour change; the readback-once half of C2 is
  fb2d3f6d. Tested on U1 (s1184): dcomp tests at both widths with the GPU route on and off, 0 failures, scenes
  pixel-identical; dxgi tests at both widths, the same 59 failures (Xvfb fullscreen and refresh rate) as without it.

## wined3d: whole-pixel DirectComposition scenes composed in one GLSL pass (D-GPU 1a, Wine branch `claude/dcomp-gpu-scene` a1c8b3b1, 2026-12-10)

* `dlls/wined3d/swapchain.c`:
  * `swapchain_gl_composite_scene`, called in `swapchain_gl_present` before the CPU compositor, composes in one
    fragment pass the scenes that `dcomp_gpu_scene_qualify` accepts: whole-pixel translations, no clip, isolated
    groups below opacity 1 with at most one layer, and at most 8 content layers on the GPU in 8-bit RGBA/BGRA.
  * The pass does the CPU compositor's blend in its order, in float, over the same underlay.
  * Other scenes fall back, counted in `gpu_scene_fallbacks` with the reason in `gpu_scene_reason` (the new fields of
    `struct wined3d_dcomp_stats`, `WINED3D_DCOMP_GPU_*` in `include/wine/wined3d.h`).
  * Programs are compiled after a CPU-composed present, one per present; `WINE_DCOMP_GPU=0` turns the route off.
  * `dcomp_scene_publish` reads the target's `WS_EX_LAYERED` once per Commit and the scene update carries it to the
    CS, so the route makes no win32u call per present.
* `dlls/wined3d/wined3d_gl.h`, `device.c`: the programs live in `wined3d_device_gl` and are deleted with the blitter.
* `dlls/wined3d/context_gl.c`: `wined3d_context_gl_unload_numbered_arrays` is no longer static.
* `dlls/dcomp/tests/dcomp.c`: `test_gpu_scene` compares the route's pixels with a `WINE_DCOMP_GPU=0` child and
  checks that a clip, a sub-pixel offset, a scale and a multi-layer group below opacity 1 fall back.
* Why: Notepad's composition islands are premultiplied, so they missed the narrow opaque route and were composed on
  the CPU. Design and measurements are in `docs/DCOMP_GPU_SCENE.md`.

## win32u: SendMessageCallback without a callback is a notification (B230 side finding, Wine branch `claude/smcb-notify-flags` c76b1441, 2026-12-05)

* `dlls/win32u/message.c` `send_message_callback`: with a NULL callback the message is sent as `MSG_NOTIFY`, not
  `MSG_CALLBACK`; `process_message` still queues a same-thread `MSG_NOTIFY` without a callback when its data is 1, and
  `send_notify_message` clears the new fields.
* Why: on Windows (black-box probe, 64 and 32 bit) a queued SendMessageCallback without a callback reaches the window
  procedure with `InSendMessageEx` == `ISMEX_NOTIFY`, and `ReplyMessage` returns TRUE without adding `ISMEX_REPLIED`;
  Wine gave `ISMEX_CALLBACK`. The server drops a `MSG_CALLBACK`'s data, so the sender picks the type.
* Tests in `dlls/user32/tests/msg.c` `test_InSendMessage` (other thread; same thread with data 1 and 0) pass on Windows 11;
  lab user32:msg x86_64 and i386 show no new failures.

## win32u: CoreMessagingXP's completion list; Drain2 takes one argument (B230, Wine branch `claude/b230-coremessaging-1175`, 2026-12-05)

The branch carries Init2/Drain2 (the entry "`set_queue_completion`" below, now replaced by `create_queue_completion`), the
completion list, and the review changes for batch 1175, rebased on Wine development 39b0b2b0 with server protocol 1015:
* `server/queue.c`, `server/handle.c`/`handle.h`, `server/protocol.def` (`create_queue_completion`): the server creates the
  thread's unnamed completion port, links it to the message queue and returns a protected handle
  (`alloc_owned_protected_handle`); Init2 no longer creates the port on the client side. The handle is closed and the
  link dropped in `free_msg_queue` when the thread ends (`close_owned_protected_handle`), with `msg_queue_destroy` as the
  fallback. Measured on Windows 11 (x64 and WoW64, termport-probe): the handle is invalid as soon as the thread is
  signaled, after a normal exit and after TerminateThread.
* `dlls/win32u/message.c` `deliver_core_completion`: without the completion list a zero-APC packet is sent as (0x60, 3, 0)
  inside the wait and the wait goes on (measured; Wine posted (1, 0)).
* `wait_message`: a loop with an absolute deadline; a completion that is not input does not end the wait, and the thunk
  locks are released and restored per round. Measured: delivery ignores the wake mask, and SendMessage and
  SendMessageTimeout (SMTO_BLOCK, SMTO_NORMAL) deliver during the call.

* `dlls/win32u/message.c` (`core_completion_list`, `push_core_completion_key`, `drain_core_completions_to_list`,
  `core_wake_retrieved`, `deliver_core_completion`, `NtUserDrainThreadCoreMessagingCompletions2`, the posted-0x60 retrieval
  in `peek_message`), `ntuser_private.h` (`core_wake_posted`): while the last slot of the thread's 64-bit TEB
  Win32ClientInfo (offset 0x9e8) holds a buffer address, a zero-APC completion is not sent as (0x60, 3, 0): its key is pushed
  on the LIFO whose head is at offset 8 of the buffer (the key's record gets the old head in its first field; 32-bit under
  WoW64). A message wait in that mode puts the keys on the list, posts one (0x60, 1, 0) to the first window until that
  message is retrieved, and returns for it (also with a zero timeout); retrieving it moves the packets that arrived since.
  Nothing is posted when no key went on the list (a PeekMessage filter naming 0x60 delivers too). APC packets keep (8, apc). Without the slot the
  drain sends (3, 0) to the given window for each zero-APC packet (measured, drain5-probe).
* `NtUserDrainThreadCoreMessagingCompletions2(HWND)`: one argument (`include/ntuser.h`, `win32u.spec`, `user32.spec` #2670,
  `win32syscalls.h`, `dlls/win32u/main.c`, `dlls/wow64win/user.c`). Measured: 32-bit callers push one argument and the callee
  pops 4 bytes; the 4-argument stdcall entry unbalanced their stack.
* Why: the Windows App SDK's DispatcherQueueController (CoreMessagingXP, from build 26100) stores that buffer in the slot and
  flushes the list right after its drain; under Wine nothing reached the list, so its DispatcherQueueTimer never ticked
  (B230; cmxp-timer-probe: 0 ticks under Wine, 1 on Windows 11).
* How it was found (black box, clean-room rules; no disassembly, symbols or code dumps), in a probe process of our own on
  Windows 11 (`tests/uwp/alpc/cmxp-timer-probe.c` switches CMXP_STAGES, CMXP_TEBDIFF, CMXP_CLEAR9E8, CMXP_LAYOUT,
  CMXP_WAITTEST, CMXP_IAT32): a stage bisect with the probe's own packets and drains (the (3, 0) stops after
  CreateOnCurrentThread); a data-only TEB diff across that call (pointers labelled by module only); clearing and restoring
  the slot toggles the (3, 0); data reads of the buffer around drains of the probe's packets; wintrace boundary traces of
  exported calls; for 32-bit, CoreMessagingXP's GetProcAddress import entry redirected (data) to a logger of the
  #2669/#2670 arguments, results and stack delta.
* Test: `dlls/user32/tests/msg.c` `test_core_completion_list` (the drain, the wait and its wake, the slot cleared), the
  narrow wake mask, SendMessage/SendMessageTimeout delivery, the strict zero-APC (3, 0) check and
  `test_core_port_thread_exit` (normal exit and TerminateThread), all at 64 and 32 bit.
* Lab (U1 guest, candidate s1174b: Wine 39b0b2b0 with this branch, assembled with WE master 0c250807, clean WoW64
  build, Xvfb 1920x1080): user32:msg x86_64 and i386 32612 tests, 188 failures each, the same failure texts as before the
  branch (B246); cmxp-timer-probe at 26100 ticks at 64 and 32 bit (0 before); Notepad at 26100 opens the File menu in 6
  of 6 launches (fast-np.sh, no fail-fast).

## wow64: TokenIsRestricted refused to 32-bit processes (BNPAD-2, Wine branch `claude/wow64-token-isrestricted` 54ef7036, 2026-12-05)

* `dlls/wow64/security.c` `wow64_NtQueryInformationToken`: `TokenIsRestricted` returns STATUS_INVALID_INFO_CLASS.
* Why: measured on Windows 11 with a probe over every class 1..63 on the process token, 64-bit against WoW64; class 40
  is the only one Wine's wow64 layer answered where Windows refuses.
* Test: `dlls/advapi32/tests/security.c` `get_token_is_restricted` checks the refusal under WoW64.

## wow64: ALPC messages for 32-bit processes as on Windows 11 WoW64 (BNPAD-1, Wine branch `claude/alpc-wow64-tests` 68512813, 2026-12-05)

* `dlls/wow64/wow64_private.h` `alpc_port_message_64to32`: a received message's type gets 0x1000;
  `alpc_port_message_attributes_64to32`: the context attribute's message and callback ids are left as the caller had them.
* Why: measured on Windows 11 with `ntdll:alpc` at 32 bit (18 failures before). No Wine module receives ALPC messages
  in 32-bit code, so only programs see the change.
* `dlls/ntdll/tests/alpc.c` expects the WoW64 values and skips the token checks where `TokenIsRestricted` fails (BNPAD-2);
  passes on Windows 11 at 64 and 32 bit and in the lab.

## server, ntdll: ALPC ports with ALPC_PORTFLG_NON_BLOCKING_RECEIVE do not wait for a message (B230 side finding, Wine branch `claude/alpc-nonblocking-receive` 34bf2261, 2026-12-05)

* `server/alpc.c` `alpc_send_receive`: an empty receive on a port created with `ALPC_PORTFLG_NON_BLOCKING_RECEIVE` fails
  with `STATUS_UNSUCCESSFUL` at once, timeout or not; a synchronous request still waits for its reply.
* `dlls/ntdll/unix/alpc.c` `NtAlpcConnectPort`: the connection waits for the server's answer as a synchronous request, so
  a non-blocking client port still connects.
* Why: CoreMessaging creates its registrar port with flags 0x70000. On Windows 11 (black-box probe) an empty receive on
  such a port returns at once and leaves the buffer alone; Wine waited, and CoreMessaging sent itself an extra wake-up
  datagram. This does not fix B230 itself.
* Test `test_alpc_nonblocking_receive` in `dlls/ntdll/tests/alpc.c` passes on Windows 11 at 64 and 32 bit and in the lab
  (alpc x86_64 and i386: 0 failures).

## winewayland.drv, win32u: rotated outputs; frame change on a scale change for hosted frames only (Wine branches `claude/wl-driver-nits` 6fd0ff1c, 76f01ebe and `claude/wl-rotation-fix` 30e81055, 2026-12-04)

* `dlls/winewayland.drv/window.c` (6fd0ff1c): the `WM_WAYLAND_WEX_UPDATE` after a scale change runs the
  `SWP_FRAMECHANGED` `SetWindowPos` only for a hosted frame (`WEX_WAYLAND_HOST_PROP`); other windows take the refresh
  without it. Why: every window got a full frame recalculation and repaint per scale change; only a hosted frame's
  client-hole extents need it, and win32u already changes the others (review nit 4.3 of B208).
* `dlls/winewayland.drv/wayland_output.c`, `display.c`, `waylanddrv.h` (76f01ebe): the output's `wl_output` transform is
  read. While it rotates by 90 or 270 degrees the current mode has width and height swapped, and every mode reports
  `dmDisplayOrientation` (DMDO_90/180/270, mapped as winex11 maps RandR's rotation). Why: a rotated panel kept its
  landscape mode, so its monitor rectangle and the logical-to-physical map were wrong (review nit 1.6 of B208).
* `dlls/win32u/sysparams.c` `add_modes` (30e81055): when the emulated current mode kept from the registry has another
  orientation than the driver's current mode, the physical mode is used. Why: a driver with one host mode (Wayland)
  gets an emulated mode list; after a rotation the kept landscape mode stayed current while every generated mode had
  the new orientation, so `EnumDisplaySettings` without `EDS_ROTATEDMODE` listed none. On Windows, rotating changes
  the current mode.
* Checked on wexgpo3: orientation 1/2/3/0 for transforms 90/180/270/normal, 800x1280 and 18 portrait modes at 90/270,
  dpi 144 at scale 1.5 + 90; placement series with the switch on and off; `user32` counts unchanged.

## win32u: maximized windows follow a new work area in their own DPI; bits survive a surface swap (B232, Wine branch `claude/b232-workarea-dpi` b4057076, 8e863dae, 2026-12-04)

* `dlls/win32u/sysparams.c` (`SPI_SETWORKAREA` with a non-zero uiParam, our re-maximize of the maximized windows on the
  changed monitor): `get_min_max_info` and the `SetWindowPos` run in the window's DPI awareness context.
* Why: `get_min_max_info` answers in the window's DPI and the position was set in the caller's (Explorer, per-monitor aware),
  so a DPI-unaware window maximized on an output whose scale changed got its 96-dpi size as pixels and shrank by the scale.
  Without monitors of another DPI the two contexts give the same numbers.
* `dlls/win32u/window.c` `apply_window_pos` (8e863dae): when a `SWP_NOREDRAW` move replaces the window's surface, the old
  client bits are copied into the new surface, as `update_window_state` does.
* Why: `calc_ncsize` leaves no valid rects for `SWP_NOREDRAW` and nothing is repainted. A scale change swaps a scaled
  surface for the driver's own, so the new surface stayed blank: a maximized DPI-unaware window going from 150% to 100%
  showed a white client until something else invalidated it. On Windows the bits stay with the window.

## winewayland.drv: hosted frames and per-monitor DPI, D6 (WAYLAND_PER_MONITOR_DPI.md, B231, Wine branch `claude/b231-host-wait` f135da78, 006de870, ba5e80dd, 2026-12-04)

* D6c, `wayland_wex.c` and `include/wexwayland.h`: a hosted frame's property `__wine_wayland_group_serial`
  (`WEX_WAYLAND_GROUP_SERIAL_PROP`) holds the serial of the last `configure_foreign` sent for its group. The shell compares it
  with the serial wexcomp tags the native client's geometry with (`wex_foreign_window_v1.geometry_source`, v18) to tell the
  answer to the current layout from a stale report. Always on; read only.
* Experimental (`waylanddpi`), `wayland_wex_update_hosting`: when a hosted top-level's scale changed and the frame's client
  size is still the one sent at the old scale, the group is not reconfigured until the frame is resized (`WM_DPICHANGED`), at
  most 2 seconds (then an ERR and the old behaviour). The size is compared, not the rectangle: a frame dragged to another
  output has moved before its DPI change resizes it. Switch off: unchanged.
* Why: the driver sent the native client the old physical client size at the new scale, before the shell's `WM_DPICHANGED`
  resize, so the client was asked for 1.5 or 2/3 of its size and the frame followed (B231).

## winewayland.drv and wexcomp: a layout for the scale the frame has left is refused (D6 follow-up 2, BINT-4; WAYLAND_SCALE_TRANSACTION.md, branches `claude/d6-bint4`: Wine d5164d4e, wexcomp 3a364291, 729293d9, 8565dc92, e432b367, d087afee, 2026-12-07)

* wexcomp, `src/protocols/wex-scene.c`: a `configure_foreign_frame` whose scale is the group's laid-out scale while the
  frame's scale (the scale of the output it overlaps most) is now another is not run; it is answered ACTIVE and kept.
  The newest refused layout runs 4 s after the first refusal unless a transaction begins first (any transaction
  discards it), and then sends no second reply. `scene->scale` is the laid-out layout's scale on every path; scales
  compare in 120ths. Test hook `WEX_TEST_STALE_LAYOUT` (1: replay an old-scale layout after a scale change; 2: also
  hold Wine's next request 6 s, `src/protocols/wex-window.c`).
* Wine, `wayland_wex.c` `wayland_wex_update_hosting`: a layout is also sent when the window's scale differs from the
  scale of the last one sent, so a refusal is always followed by a layout for the new scale (a conversion that left the
  mapped rectangle unchanged sent none).
* Why: Wine could send the layout for the scale it was leaving after the output changed (its scale comes from its
  monitor data and lags the compositor by up to about 3.4 s); that layout's frame never answered and the right layout
  came about 4 s after the change, through two 2 s timeouts (KNOWN_BUGS BINT-4).

## winewayland.drv and wexcomp: a hosted layout carries its frame's extent and scale (D6 follow-up 1, never drop; WAYLAND_SCALE_TRANSACTION.md, branches `claude/d6-never-drop`: Wine 99c72bc8, wexcomp 25e097ac, 20451333, 378931f5, d2d43491, 7df99898, 2026-12-07)

* wexcomp, `protocols/wex-window-v1.xml`: manager version 19. `wex_window_v1.configure_foreign_frame(serial, x, y,
  width, height, frame_width, frame_height, scale)`: `configure_foreign` plus the frame's logical size for the layout and
  the scale it is for (1/120). `wex_window_manager_v1.set_frame_events(enabled)`: a manager bound at 19 or later receives
  the `frame` event only after asking (bindings at 14-18 keep the broadcast). `wex_window_v1` and
  `wex_foreign_window_v1` are declared at 19 (they take the manager's version).
* wexcomp, `src/protocols/wex-scene.c`: with an extent, a layout transaction takes the frame's margins from it (no ratio,
  no earlier frame; the scene records margins only from requests), a transaction whose frame did not answer in time
  keeps the group at the requested box and extent instead of adopting it again, and the frame is waited for, bounded by
  a 2 s timer that clips the group to the frame. The ring is clipped to the frame's buffer. Test hooks
  `WEX_TEST_FRAME_LATE`, `WEX_TEST_FRAME_STUCK`. Without an extent (a driver older than this), unchanged.
* Wine, `wayland.c`: the driver binds the manager at 19 when offered (else 11, never 14-18, which would wake it on every
  frame) and has empty `frame` and `shell_key` handlers. `wayland_wex.c` `wayland_wex_update_hosting`: at 19 it sends
  `configure_foreign_frame` with the size of the window rectangle mapped as the frame's viewport destination and
  `window.scale`. `wex-window-v1.xml` follows wexcomp.
* Why: the compositor inferred the frame around the client box from an earlier frame scaled by the scale ratio; a frame
  that lagged gave impossible margins, so a layout that timed out before the frame answered dropped and adopted the
  group again (KNOWN_BUGS BINT-3), and the inference is also where a layout for another scale went wrong (BINT-4).

## wexcomp: hosted geometry says which configure it answers, maximized Wine windows follow a layout change, surface effects, shadow and buffer edges (D6a, B232, G1b, B233, BGFX-1, 2026-12-04)

* D6a, `protocols/wex-window-v1.xml` and `src/protocols/wex-window.c` (branch `claude/wexcomp-geometry-source` c6850a70):
  `wex_foreign_window_v1.geometry_source(serial, scale)` (v18) before each native geometry event: the serial of the group's
  `configure_foreign` the geometry answers (0 for a change the native client made itself) and the output scale used, in
  units of 1/120. Test in `tests/wex`.
* B232, `src/view.c` `view_adjust_for_layout_change` (branch `claude/wexcomp-b232-max-relayout` f9189b75): a maximized or
  fullscreen Wine window that hosts no native client gets its maximized or fullscreen geometry again on a layout change.
  Wine's other windows are still left to Wine. Why: a maximized xdg toplevel takes its size from the configure; Wine
  re-maximizes it for the new work area and waits for that configure, and none came after an output scale change.
* G1b, `protocols/wex-window-v1.xml`, `src/protocols/wex-window.c`, `src/xdg.c` (branch `claude/wexcomp-layer-surface`
  53b5c24d, test 1ebcd2c2): `wex_window_manager_v1.get_surface_effects` (manager v17) gives any `wl_surface` a role-less
  `wex_surface_effects_v1` with double-buffered `set_corner_radius` and `set_filter`, applied with the surface's committed
  (or a synchronized subsurface's cached) state. Why: a layer is a `wl_subsurface` and cannot also take the
  `wex_render_surface_v1` role (`WAYLAND_DCOMP_LAYERS.md`). No consumer until G2.
* B233, SceneFX `box_shadow.frag` (gles2 and gles3; branch `claude/wexcomp-b233-shadow` 1b281755): the shadow's clip ramp
  is inset 1 px instead of 0.75 px, so it ends on the window's edge. Why: with svga's pixel centres the first column outside
  the window sat inside the ramp and kept only 84 % of its shadow; the edge falloff was not monotonic. Noted in
  `subprojects/scenefx/WEXCOMP-NOTES.txt`.
* BGFX-1, SceneFX `tex.frag`, `quad_round.frag`, `quad_grad_round.frag` (gles2 and gles3; branch
  `claude/wexcomp-bgfx1-edge` f969ae90): a buffer's and a rounded rect's edge fade starts on the edge
  (`corner_alpha(size, position)`), not 0.25 px (buffers) or 0.5 px (rects) inside it. Why: with svga's pixel centres
  the left and top columns of every buffer were drawn at 84 % (rounded rects would be 50 %). On llvmpipe straight edges
  are unchanged; rounded-corner bands move 0.25 or 0.5 px outward.
* G1b review, `src/protocols/wex-window.c`, `protocols/wex-window-v1.xml` (branch `claude/wexcomp-fx-nits-v2` f73fa284,
  2ed64656, 1edd4dd2): a `wex_surface_effects_v1` tracks the scene buffers that show its surface (a `wlr_addon` on each
  buffer node, dropped with the node) and pushes its state to them only when it changed. A whole-scene walk remains only
  to discover buffers: for a surface with none tracked, and after a tracking allocation failed. Thumbnail mirrors get the
  corner clip but never the filter. `set_filter` with a value outside the enum raises the new `invalid_filter` error.
  Why: every commit of a surface with effects walked the whole scene.
* BGFX-4, `src/server.c` (branch `claude/wexcomp-bgfx4-vmwgfx` 3258e502): wexcomp installs its own linux-dmabuf check
  (`wlr_linux_dmabuf_v1_set_check_dmabuf_callback`). It imports the buffer's planes with `DRM_IOCTL_PRIME_FD_TO_HANDLE`
  and closes the handles with `DRM_IOCTL_GEM_CLOSE`, as wlroots does. The first time a close fails it logs once and from
  then on checks each buffer by importing it into the renderer (`wlr_texture_from_dmabuf`, then destroying the texture).
  Why: wlroots 0.18.2 refuses every client dmabuf when closing the imported handle fails, and vmwgfx (VirtualBox,
  VMware) always fails that close with EINVAL, so Wine's GL windows were killed (`invalid_wl_buffer`).

## winewayland.drv: per-monitor DPI on Wayland, D1+D3, experimental, off unless `WINE_EXPERIMENTAL=waylanddpi` (Wine branch `claude/wl-dpi-driver` dff534b6, merged into `claude/wl-dpi-core` 4be1cd5f, 2026-12-04)

* `include/wine/experimental.h`: `__wine_experimental_enabled_unix(name)` for unix libraries (`WINE_UNIX_LIB`), reading
  `getenv("WINE_EXPERIMENTAL")` with the PE function's rules. `wayland.c` `wayland_experimental_dpi()` reads `waylanddpi` once.
* D1, `display.c` `wayland_add_device_source`: each output reports its DPI, 96 x longer side of the mode / longer side of the
  logical size, rounded (the system DPI without a mode or logical size).
* D3, top-level surfaces: the scale is the window's monitor DPI / 96 from win32u (`wayland_surface_update_scale`, called from
  `WAYLAND_WindowPosChanged` and at `wayland_surface_make_toplevel`); the compositor's preferred scale, `choose_scale`,
  `WM_WAYLAND_CHOOSE_SCALE`, `WM_WAYLAND_SCALE_RESTORE` and the shell's conversion wait (`wayland_wex.c`) are not used for
  them. Other roles keep the compositor's hint. Switch off: unchanged.
* Why: one owner of a window's scale (win32u, with D2 below); the shell side is D4 in `WAYLAND_PER_MONITOR_DPI.md`.

## win32u: mixed-DPI virtual coordinates and cross-DPI moves as on Windows (D5 of WAYLAND_PER_MONITOR_DPI.md, Wine branch `claude/wl-dpi-core` 9c759569, 45c13cc4, 11e215a2, 2026-12-04)

* `dlls/win32u/sysparams.c` `monitor_virt_shift`, used by `map_monitor_rect_raw_to_virt`, `map_monitor_rect_virt_to_raw` and
  `monitor_get_rect`: in an unaware or system-aware view a monitor scales around (0,0), except that one which would then overlap
  a monitor of another DPI keeps its physical top left (rule 11 of `WINDOWS_MONITOR_DPI.md`, measured on Windows 10 22H2).
* `dlls/win32u/window.c` `notify_dpi_change`: `WM_DPICHANGED`'s rectangle is the window's own rectangle (a per-monitor aware
  window's coordinates do not depend on its DPI), not one mapped through the old DPI.
* `dlls/win32u/window.c` `map_dpi_winpos`: a `SetWindowPos` of a top-level window between a monitor-aware and an unaware
  context maps through the monitor (`map_rect_raw_to_virt` / `map_rect_virt_to_raw`) instead of scaling by the window DPI;
  child windows keep the plain scaling.
* Why: an unaware program on the 150% monitor of a 100/150 pair saw the monitor at the wrong place, and a cross-DPI move of a
  top-level window landed scaled around (0,0). Without monitors of different DPI nothing changes.

## server, win32u: a top-level window's monitor DPI and WM_DPICHANGED as on Windows (D2 of WAYLAND_PER_MONITOR_DPI.md, Wine branch `claude/wl-dpi-core` ed7fe035 on 6d382ebe, 2026-12-04)

* `server/window.c` `set_window_monitor_dpi`: on a tie between the two largest parts of a window, the monitor its previous
  rectangle was on wins; a minimized window keeps its DPI. New `update_window_monitor_dpis`, called by
  `set_winstation_monitors` (`server/winstation.c`) when the monitors changed: every top-level window gets its monitor's DPI again,
  and a visible one whose DPI changed is posted the new internal message `WM_WINE_DPICHANGED` (old DPI in wparam,
  `include/ntuser.h`, name in `dlls/win32u/spy.c`).
* `dlls/win32u/sysparams.c` `monitor_dpi_from_window_rect`: the same tie rule for a top-level window's surface scale, used by
  `get_window_surface` and `apply_window_pos` (`dlls/win32u/window.c`); a minimized window keeps its stored scale.
* `dlls/win32u/window.c` `notify_dpi_change`, called after `WM_WINDOWPOSCHANGED` in `set_window_pos` and for
  `WM_WINE_DPICHANGED` (`message.c`): when the window's DPI changed it refreshes the frame (surface scale, non-client metrics); a
  per-monitor aware window then gets `WM_DPICHANGED` with its top-left and its size scaled new/old, or for a maximized window its
  unchanged rectangle while its restore size scales old/new. Unaware and system-aware windows get no message.
* Why: Windows' rules 1, 2 and 5-8 of `WINDOWS_MONITOR_DPI.md`; with this win32u owns a window's scale and the driver only
  reports monitors. Without monitors of different DPI nothing changes.

## cryptxml: real decoding and verification, CryptXmlGetReference, CryptXmlSetHMACSecret; bcrypt: a key's algorithm name; xmllite: character references (B236, Wine branch `claude/b236-cryptxml` on 02a65bd0, 2026-11-30/12-01)

* `dlls/cryptxml/cryptxml.c`, new `c14n.c` and `cryptxml_private.h`, `cryptxml.spec`, `Makefile.in` (imports bcrypt,
  crypt32, shlwapi, xmllite), `include/cryptxml.h` (two prototypes); `dlls/bcrypt/bcrypt_main.c` (one property);
  `dlls/xmllite/reader.c` (one line). Commits: 1e7d641e decoding, 49678d02 verification, f10200f4
  `CryptXmlGetReference`, 8281f6dd tests; first review: 6693b5f2 identifiers, 43e87f5d no C14N 1.1, e11d750c no
  PrefixList, cdb03d8e bcrypt, 15bf982a key algorithm, d7de407d text, cf1f706b limits, 42a70b6f serialization, 064c5e57
  HMAC compare, c561f904 c14n.c; second review: b042a8a2 checked lengths, dcb4a294 handle table, 8f70787f xml:*
  attributes, 874ffcbd empty values, 6b3f8997 xmllite, d904a4ba HMACOutputLength, 0d4e5b46 bcrypt NULL buffer,
  7ec5fd7d tests; 164626d8 attribute CR LF; third review: 18394a3d odd-length input, 72e0f038 double free,
  42647a81 empty handle table, 9b4f0193 encoding guard, 364d45a9 tests, 8cda4e7d comment.
* Decoding: xmllite builds a tree of the document; malformed, truncated or trailing input and a Signature element of the
  wrong shape (no SignedInfo, bad base64) fail with WS_E_INVALID_FORMAT and a null handle, an empty blob with E_INVALIDARG
  (handle untouched), an unknown canonicalization method (C14N 1.1 included) with CRYPT_XML_E_TRANSFORM. Every attribute
  whose local name is "id" in any case and namespace names an element; two elements of one name fail the decode with
  CRYPT_XML_E_NON_UNIQUE_ID (signature wrapping). Limits at native's measured thresholds: 16 signatures by default
  (CRYPT_XML_PROPERTY_MAX_SIGNATURES, CRYPT_XML_E_TOO_MANY_SIGNATURES), nesting 31 and 128 attributes per element,
  namespace declarations included (WS_E_QUOTA_EXCEEDED). CRYPT_XML_PROPERTY_MAX_HEAP_SIZE limits the decode's
  structures with WS_E_QUOTA_EXCEEDED, text not counted as on native; Wine's accounting is its own, so only clearly
  small and large limits match native (100 bytes fail, 1 MiB passes for a small document), not the exact threshold.
  An empty DigestValue or SignatureValue fails with CRYPT_XML_E_UNEXPECTED_XML; HMACOutputLength must be a 32-bit
  unsigned number (WS_E_INVALID_FORMAT, WS_E_NUMERIC_OVERFLOW). Buffer and array sizes are checked; a canonical form is
  limited to INT_MAX / 3 characters so that it converts to UTF-8 whole. Every ds:Signature becomes a
  CRYPT_XML_SIGNATURE with its references; `SignedInfo.Encoded` is SignedInfo's canonical form; the RSA key of a
  KeyValue is imported as `hVerifyKey`.
* Verification: SignedInfo is canonicalized (Canonical XML 1.0 and Exclusive XML Canonicalization, with or without
  comments, `c14n.c`; an InclusiveNamespaces PrefixList is ignored on SignedInfo and refused in a transform, like
  native) and the signature value checked with bcrypt: RSA PKCS#1 v1.5 or ECDSA with the caller's key, whose algorithm
  must match the method (`BCRYPT_ALGORITHM_NAME`), HMAC with the secret of `CryptXmlSetHMACSecret` and no key, compared
  in constant time over the full length (HMACOutputLength is not read, as on native). Only a valid signature value leads
  to the references: same-document URIs, transforms (enveloped signature, the canonicalizations, base64), digests
  SHA-1/256/384/512. HRESULTs as measured on Windows 11: no key or a mismatched key CRYPT_XML_E_VERIFY_FAILED, an
  unresolved reference CRYPT_XML_E_UNRESOLVED_REFERENCE, an unsupported transform CRYPT_XML_E_TRANSFORM, an unsupported
  digest or signature method CRYPT_XML_E_ALGORITHM; a digest mismatch is S_OK with DIGEST_INVALID. Signature-value and
  digest results stay apart; nothing is marked valid without being checked. A reference to an element that has or
  inherits xml:* attributes other than xml:base (xml:id, xml:lang) is DIGEST_INVALID, as on native 64-bit (native 32-bit
  crashes there).
* Threads: handles are looked up in a table of live handles under a global lock, never dereferenced before; a call
  takes its document reference under the lock, CryptXmlClose removes the document's handles under it; calls on a
  document are serialized unless CRYPT_XML_FLAG_NO_SERIALIZE.
* `CryptXmlGetReference`: the reference's structure, owned by the document; other handle types CRYPT_XML_E_HANDLE with
  the pointer cleared, NULL arguments E_INVALIDARG. `CryptXmlClose` of a signature or reference handle is S_FALSE.
* `dlls/bcrypt/bcrypt_main.c`: `BCryptGetProperty(BCRYPT_ALGORITHM_NAME)` on a key handle returns its algorithm's name
  ("RSA", "ECDSA_P256" as on Windows 11), and its size for a NULL buffer; was STATUS_NOT_SUPPORTED. Test in
  `dlls/bcrypt/tests/bcrypt.c`.
* `dlls/xmllite/reader.c`: a character reference for a tab, line feed or carriage return was returned as a space, in
  text and attribute values; Windows' xmllite keeps the character (measured on Windows 11). Tests in
  `dlls/xmllite/tests/reader.c`.
* Not done (each reports failure, never valid): external references, DSA and X509Data keys from KeyInfo, Object
  elements (`cObject` stays 0), custom transform chains, the encode and sign side. Like native cryptxml (not xmllite,
  measured on Windows 11), a literal CR LF in an attribute value canonicalizes as two spaces: cryptxml makes such
  pairs CR CR before xmllite reads the input (164626d8), only in UTF-8, UTF-16 and declared ASCII-compatible
  encodings; xmllite is unchanged. UTF-16 of an odd length fails with WS_E_INVALID_FORMAT, as on native. Open: Wine's
  xmllite detects no UTF-16BE without a declaration and knows few declared encodings (existing limitations). Not testable portably: canonical forms beyond INT_MAX / 3 characters (more memory than a test can use) and calls
  racing with CryptXmlClose (freed memory on Windows; tested on Wine only).
* Clean room: Wine source, Microsoft's public CryptXML reference pages and synthetic documents signed for the tests with
  throwaway keys; native behaviour measured black-box with the test itself on the Windows 11 host.
* Tests: `dlls/cryptxml/tests/cryptxml.c`, 0 failures: Wine x86_64 and i386 (WoW64 build, wexgpo2) 2361 tests,
  Windows 11 host 64-bit 2345 and 32-bit 2253 (the close race skipped on Windows, the xml:* attribute cases on 32-bit).
  bcrypt:bcrypt 23577 and xmllite:reader 2170 tests, 0 failures at both widths under Wine.

## d2d1, d3d11: update rectangles of XAML's text atlas (UWP, Wine branch `claude/d2d-update-rect` 3dc4ca23 on ea866512, 2026-11-28)

* `dlls/d2d1/device.c`: slot 9 of the device context's private interface {2ea67ed7-d42e-4c07-9dd5-a91ea23e01d2} is
  `(bitmap, const D2D1_RECT_U *rect)`: drawing on that bitmap, Clear included, stays inside the rectangle until `(bitmap, NULL)`.
  `d2d_device_context_draw` also takes into its scissor rectangle the rectangle that d3d11's slot 6 put on the target's texture.
* `dlls/d3d11/device.c`: slots 6 `(texture, const RECT *rect, 0)` and 7 `(texture)` of the private compositor interface
  {26c5dc23-e49c-4b0a-8f79-e7b1ac804d32} begin and end an update of that rectangle of a texture (were no-ops). The rectangle is
  private data of the texture (GUID {7a0c5d3e-51b2-4f0a-9c6e-2b1d8f43a765}, used by d2d1 only); Direct3D drawing is not confined.
  Slot 7 flushes the immediate context, so a device that opened the texture through an NT handle sees the update.
* Why: XAML of the Windows App SDK draws each run of text and each icon into its own rectangle of a shared atlas and clears it
  first; with the stubs every Clear wiped the whole atlas. The compositor thread samples the atlas on its own device, and Wine's
  sharing writes back on Flush only, which XAML never calls. Together with dwrite's base-direction method (next entry) Notepad's
  tab, menu, toolbar and status bar text is drawn (lab dev1, 2026-11-28).
* Measured on Windows 11 (`tests/uwp/alpc/d2d-m9-probe.cpp`, `d3d11-m6-probe.cpp`, `d3d11-share-probe.cpp`): inside the rectangle
  the drawing lands, outside it the texture reads zero; after slot 7 the creating device reads zero everywhere and a device that
  opened the texture does not see the update (Windows hands it to the compositor another way). Wine keeps the pixels outside the
  rectangle and publishes on slot 7. x86_64 only (the interfaces are).
* Tests: `dlls/d2d1/tests/d2d1.c` `test_context_private_update_rect`, `test_context_d3d11_update_rect` (only what holds on Windows).
  Wine d2d1: x86_64 23816, i386 23380 tests, 0 failures. d3d11:d3d11 unchanged (the shared-resource failures at d3d11.c:35434
  and :35696 and the exit code 5 are the same without the change).

## dwrite: the text analyzer's private method 3, base direction of a range (UWP, Wine branch `claude/dwrite-base-direction` 2896f762 on ea866512, 2026-11-27)

* `dlls/dwrite/analyzer.c`: slot 3 of the private analyzer interface {b7e6163e-7f46-43b4-84b3-e4e6249c365e} is
  `(source, position, length, BOOL *rtl, BOOL *no_strong, buffer, flags)`: the first strong character of the range (L, R, AL;
  LRM/RLM count, embedding and isolate controls don't) gives the direction; with none, the paragraph direction and
  `no_strong` TRUE. Length 0 reads no text; the buffer is never written. x86_64 only.
* Why: XAML of the Windows App SDK asks it for every run of text it lays out (Notepad's bars).
* Measured on Windows 11 with `tests/uwp/alpc/dwrite-ta3-probe.cpp`. Test `dlls/dwrite/tests/analyzer.c`
  `test_private_base_direction` (26 cases, 64-bit). Wine x86_64 454292, i386 454164 tests, 0 failures; Windows 4435750, 0 failures.

## coremessaging: Windows.System.DispatcherQueue, experimental, off unless `WINE_EXPERIMENTAL=dispatcherqueue` (UWP, Wine branch `claude/coremessaging-dq` d840cb8f, 2026-11-27)

## win32u: NtUserDrawIconEx releases the icon before drawing (UWP, Wine branch `claude/drawiconex-unlock-v2` 0070e181 on 99760120, 2026-11-28)

* `dlls/win32u/cursoricon.c`: `NtUserDrawIconEx` copies the icon frame (bitmaps, size) and releases the icon object, and with
  it the user lock, before it draws; stock Wine kept the icon, and so the user lock, through the whole drawing.
* Why: drawing locks the destination DC, and updating a window DC takes the user lock after the DC lock (`update_dc` ->
  `update_visible_region` -> `get_win_ptr`). With two threads on the same window DC the two orders deadlocked; a thread
  exiting with the loader lock then queued on the user lock (imm32's thread detach, `NtUserQueryInputContext`) and the whole
  process stopped. Notepad of the Windows App SDK, lab dev1 with WINEDEBUG trace+dxgi: about 1 run in 3 froze (typing stopped
  after the first key); 0 of 10 with the change. A separate startup stall (the page never loads) is not fixed by this. Found with a lab-only user-lock owner report
  (holder in `NtUserDrawIconEx` -> `NtGdiAlphaBlend`, waiters in `get_user_handle_ptr`).
* Side effect (review note, orchestrator): after the release a concurrent DestroyIcon/DestroyCursor from another thread can
  free `frame.color`, `frame.mask` or `frame.alpha` before they are selected; the drawing then fails, or, if a handle has been
  reused, selects an unrelated bitmap. Windows treats destroying an icon that is being drawn as an application error, so
  this is accepted. Taking a GDI reference on the bitmaps instead was not done: win32u's GDI objects have no reference count
  for this, and the copy keeps the change small.
* Stock code, independent of WineExplorer.
* Tests: user32:cursoricon x86_64 and i386, 5225 tests each, 0 failures.

## kernelbase: LCMapStringEx case mapping in place with LCMAP_LINGUISTIC_CASING (UWP, Wine branch `claude/lcmap-inplace-linguistic` f5987497, 2026-11-28)

* `dlls/kernelbase/locale.c`: an in-place call (source buffer equals destination) is accepted when the flags are LCMAP_UPPERCASE or
  LCMAP_LOWERCASE, with or without LCMAP_LINGUISTIC_CASING. Stock Wine refused any flag besides the two case flags.
  LINGUISTIC_CASING alone and other mappings (HIRAGANA, FULLWIDTH, SORTKEY) still fail with ERROR_INVALID_PARAMETER.
* Measured on Windows 11 (`tests/uwp/alpc/lcmap-inplace-probe.c`): in place, UPPER and LOWER are accepted, each with or without
  LINGUISTIC_CASING, as is TITLECASE. LINGUISTIC_CASING alone, HIRAGANA, FULLWIDTH and SORTKEY fail with error 87.
* Why: XAML of the Windows App SDK upper-cases access keys in place with UPPERCASE | LINGUISTIC_CASING. It fail-fasts when the
  call returns 0 (microsoft-ui-xaml 8b908ce2, `dxaml/xcp/components/AccessKeys/AccessKey/AccessKey.cpp`). Pressing Alt in Notepad
  crashed it.
* Tests: kernel32:locale, 2307018 tests, 0 failures on x86_64 and i386. On the Windows host, only its 33 pre-existing
  regional-format failures (locale.c:1622/1623).

## coremessaging: Windows.System.DispatcherQueue and GetDispatcherQueueForCurrentThread (UWP, Wine branches `claude/coremessaging-dq` d840cb8f, `claude/coremessaging-gdq` 3e57389e, `claude/dispatcherqueue-default` b926d60d, 2026-11-27/28)

* `dlls/coremessaging/dispatcher.c` (new), `main.c`, `private.h`, `classes.idl`, `Makefile.in` (imports user32): a system
  `Windows.System.DispatcherQueue` class (the statics) and a real queue for `DispatcherQueueController::get_DispatcherQueue`,
  `CreateOnDedicatedThread` and `CreateDispatcherQueueController`.
  * A queue belongs to one thread. It runs its work from that thread's message loop through a message-only window, high priority
    first, and any thread can queue work. A dedicated-thread queue runs its own loop.
  * `GetForCurrentThread` returns the calling thread's queue, or NULL with S_OK when the thread has none.
  * Timers are Win32 timers on the queue's window.
  * `ShutdownQueueAsync` raises ShutdownStarting, runs the queued work, completes, then raises ShutdownCompleted. A controller
    released without a shutdown shuts its queue down. `GetDeferral` on the ShutdownStarting arguments is still a stub.
* `GetDispatcherQueueForCurrentThread(IDispatcherQueue **)` (`coremessaging.spec`, undocumented): the same as
  `DispatcherQueue.GetForCurrentThread`, with a reference for the caller.
  * Measured on Windows 11 (`tests/uwp/alpc/gdq-probe.cpp`): S_OK and NULL on a thread without a queue.
  * The Windows App SDK (CoreMessagingXP, for a menu flyout's acrylic) calls it, creates a queue for the thread with
    `CreateDispatcherQueueController`, then calls it again.
* On by default since `claude/dispatcherqueue-default` (owner's decision, 2026-11-28, because Notepad's menus need it). It was
  experimental before (`WINE_EXPERIMENTAL=dispatcherqueue`); the gate, the earlier controller stub and the flag-off test are gone.
* Why: Notepad's menu flyouts need a thread queue (for the backdrop). Without it XAML fail-fasts when a flyout opens.
* Test: `dlls/coremessaging/tests/coremessaging.c`.
  * The upstream tests lose their todo_wine markers.
  * `test_DispatcherQueue_Statics` is new: GetForCurrentThread, priority order, a one-shot timer, and a controller released
    without a shutdown.
  * `test_GetDispatcherQueueForCurrentThread` is new.
  * Results: 279 tests, 0 failures on Wine x86_64 in a freshly booted prefix. A prefix without the class registration fails
    the DispatcherQueue statics tests (REGDB_E_CLASSNOTREG).

## windows.ui: a minimal system compositor and the down-level target of a shared visual handle (UWP, Wine branch `claude/system-compositor-downlevel` dd5928f6, 4f85c9c0, 2026-11-29)

* Why: the Windows App SDK paints the backdrop of a popup (Notepad's menu flyouts) with the system compositor. A colour
  brush and a sprite visual (RelativeSizeAdjustment 1,1) become the root of a target that the system compositor makes from a
  DirectComposition shared visual handle of the lifted compositor (dcomp export 1040). Wine's compositor was a logging stub
  that answered every interface, so the flyout drew black and the editor showed through.
* Measured at the interface boundary (`tests/uwp/alpc/compositor-target-probe.cpp`, with a debugger mode that reads only
  exception records and debug strings of its own child):
  * Windows 10 19045 serves the private `{4ba72ec1-8968-4103-9111-0d70575add0f}` (listed by its compositor's GetIids). Slot 8
    takes (shared visual handle, out target) and returns S_OK and an object of class
    `Windows.UI.Composition.VisualTarget (internal)`. For a window or a composition surface handle it fail-fasts (c0000602).
  * Windows 11 26300 refuses `{4ba72ec1}` and serves `{9cbd9312-...}` instead, whose slot 9 does the same
    (`Windows.UI.Composition.CompositionTarget`; a window: E_HANDLE in a fail-fast). Wine takes the Windows 10 path, because
    the application's own FrameworkUdk asks for `{4ba72ec1}` when there is no system FrameworkUdk.
  * On both, the pointer handed out is `{dba1813c-60c5-4a42-a4d2-3380cddce8a1}`, an IUnknown whose slot 4 takes the root
    visual (a sprite visual or NULL: S_OK); the object also answers ICompositionTarget, ICompositionObject and IClosable.
* `dlls/windows.ui/composition.c` (new), `composition_private.h` (new: the two private interfaces, with Wine's own names),
  `compositor_stub.c` (ActivateInstance makes a real compositor per activation), `private.h`, `Makefile.in` (dxguid, uuid,
  d3d11 delay-loaded; dcomp is loaded at run time, it has no import library).
  * Compositor: ICompositor (CreateColorBrush, CreateColorBrushWithColor, CreateSpriteVisual), ICompositor3, IClosable and
    `{4ba72ec1}`. CompositionColorBrush, SpriteVisual (ISpriteVisual, IVisual, IVisual2, IContainerVisual; stored
    properties) and the target (ICompositionTarget, ICompositionObject, IClosable, `{dba1813c}`).
  * The target opens the handle as a dcomp portal target (IDCompositionDesktopDevice slot 29, OpenSharedObject) on a dcomp
    device of its own and shows a visible colour root as a one-pixel surface scaled to cover the portal visual, which clips
    it. Other roots and brushes, and those of another compositor, are kept and not shown. The compositor's lock is held
    around dcomp calls; objects that may be another compositor's are queried, referenced and released outside it (review
    4f85c9c0). No change to dcomp, win32u or dce.c. windows.ui never writes the dcomp underlay or backdrop properties
    (`include/wine/dcomp_underlay.h`) on a window: it only opens a portal target from the shared handle, so it cannot
    overwrite or revoke an application device's underlay (Integration's review).
  * **Everything else in Windows.UI.Composition stays a stub** (E_NOTIMPL): effects, animations, clips, surface brushes,
    CreateHostBackdropBrush, visual collections, CreateTargetForCurrentView.
* `include/windows.ui.composition.idl`: ICompositor3, IVisual2, ICompositionBackdropBrush and CompositionBackdropBrush, from the
  public metadata.
* Follow-up `claude/system-compositor-tidy` 3ff45060 (review nits):
  * `include/wine/dcomp_shared.h` (new): `WINE_DCOMP_OPEN_SHARED_OBJECT_SLOT` (29), the function type and an accessor for dcomp's
    private OpenSharedObject. `dlls/dcomp/device.c` includes it and checks the slot of its extended vtable at compile time
    (C_ASSERT); `dlls/dcomp/tests/dcomp.c` and windows.ui use the constant instead of a literal 29.
  * windows.ui makes its D3D11 and dcomp devices outside the compositor's lock (they take the loader lock).
  * dcomp tests 2624 (64-bit) / 2616 (32-bit) and windows.ui:compositor 48 (64/32), 0 failures.
* Follow-up `claude/system-compositor-foreign-root` 11698ca9, 9682a310 (`include/Makefile.in` lists `wine/dcomp_shared.h`;
  without it a clean tree did not configure): a target refuses a sprite visual of another compositor with
  E_ACCESSDENIED and keeps its root, as Windows 10 19045 does ({dba1813c} slot 4, measured 64/32-bit); the public put_Root
  refuses it the same way (not measured). windows.ui:compositor 51 (64/32), 0 failures.
* **Deviation:** where Windows 10 fail-fasts (slot 8 with a handle that is not a shared visual handle), Wine returns E_HANDLE
  (the result of dcomp's OpenSharedObject). Tested on Wine only.
* Tests: `dlls/windows.ui/tests/compositor.c` (single-threaded apartment; Windows 10 refuses the activation with
  E_ACCESSDENIED in the multithreaded one). Wine 48 tests (64/32-bit), Windows 10 19045 38 (64/32, at dd5928f6; the
  second-compositor case of 4f85c9c0 not run there), Windows 11 26300 11 (64/32, the shared-target part skipped), 0 failures.
* Notepad on the rebased head (lab, 5 runs): a target and the colour for every flyout, no compositor failure; B168 2/5, B169
  2/5 (shipped 1159 without it: 3/6 and 3/6).
* Lab (Notepad, File, Edit and View menus): a target per flyout, the fallback colour #F9F9F9 shown while the flyout is open and
  cleared when it closes; the items are readable and the editor no longer shows through. Left: a black border around the
  flyout and black key-tip popups (follow-up). The colour is the application's fallback; Windows 11 shows acrylic
  (`docs/uwp/HANDOFF_NOTEPAD.md`).

## windows.ui: Windows.UI.Composition.CompositionCapabilities (UWP, Wine branch `claude/composition-capabilities-v2` fec548d1, 2026-11-28)

* `include/windows.ui.composition.idl`: `ICompositionCapabilities`, `ICompositionCapabilitiesStatics` and the runtime class,
  from the public metadata (UniversalApiContract 4.0, agile, both threading models).
* `dlls/windows.ui/compositioncapabilities.c` (new), `main.c`, `private.h`, `classes.idl`, `Makefile.in`.
  * `GetForCurrentView` fails with E_ACCESSDENIED on a thread without a DispatcherQueue (asked through
    `GetDispatcherQueueForCurrentThread`). Otherwise it returns a new object per call.
  * `AreEffectsSupported` and `AreEffectsFast` return FALSE.
  * `Changed` is accepted and never raised.
* Measured on Windows 11 (`tests/uwp/alpc/compcaps-probe.cpp`): E_ACCESSDENIED without a queue; with one, a new object per call
  that reports effects as supported and fast (on a GPU).
* Why FALSE: Wine's system compositor has no effects (`dlls/windows.ui/compositor_stub.c`). With TRUE, the Windows App SDK
  builds a Windows.UI.Composition effect graph for the menu's acrylic and fails on the missing
  `CompositionEffectSourceParameter`. With FALSE the backdrop takes its fallback colour, as on Windows without effect support.
  That colour is not painted yet: the system compositor is a stub. That is why the flyouts show a black frame and the editor
  shows through.
* Tests: `dlls/windows.ui/tests/compositioncapabilities.c`, 17 tests, 0 failures on Wine x86_64 and i386. On Windows the
  supported/fast values are hardware-dependent (`broken()`).

## user32, win32u: IsWindowInDestroy (UWP, Wine branch `claude/iswindowindestroy` 55a8d5ab, c9cd4cb5, 74567ca9, 2026-11-28/29)

* `dlls/user32/win.c`, `user32.spec`: `IsWindowInDestroy` was missing. The Windows App SDK imports it through
  `api-ms-win-rtcore-ntuser-private-l1-1-0`, and a call aborted Notepad when switching menus.
* `dlls/win32u/window.c`, `ntuser_private.h`, `include/ntuser.h`:
  * `WIN_IN_DESTROY` is set right after the HCBT_DESTROYWND hook in DestroyWindow, before the window is hidden. A child destroyed
    with its parent gets it just before its WM_NCDESTROY. It stays until the handle is freed.
  * `NtUserCallHwnd_IsWindowInDestroy` is a new code, appended after `NtUserCallHwnd_PresentClientSurfaces`.
  * Windows of other processes report FALSE.
* Measured on Windows 11 (`tests/uwp/alpc/iswindowindestroy-probe.c`):
  * a live window or the desktop window gives 0;
  * NULL or a destroyed window gives 0 with ERROR_INVALID_WINDOW_HANDLE;
  * a window passed to DestroyWindow is in destroy from right after the CBT hook: through its hiding, deactivation and loss of
    focus, then WM_DESTROY and WM_NCDESTROY. The value is 0x80; Wine returns TRUE;
  * a child destroyed with its parent is not in destroy during its WM_DESTROY, only from its WM_NCDESTROY on.
  * Wine's output of the probe now matches these values.
* Why the timing matters: with the flag set only at WM_DESTROY, and on children at their WM_DESTROY, XAML got different answers
  than on Windows. Notepad then fail-fasted after Alt+E in 3 of 3 runs (lab, same build). With Windows' timing, 3 of 4 runs
  get through File, Edit and View.
* Tests: `test_IsWindowInDestroy` in `dlls/user32/tests/win.c`. It checks a live, NULL, desktop and destroyed window, the hiding
  during DestroyWindow, WM_DESTROY and WM_NCDESTROY, and a child. user32:win on x86_64 and i386 shows only the 3 pre-existing
  mouse-input failures of the lab (win.c:10628/10693/10694).

## dataexchange: CoreDragDropManager remove_TargetRequested and AreConcurrentOperationsEnabled (UWP, Wine branch `claude/dragdrop-remove-target` c89b1cef, 2026-11-29)

* `dlls/dataexchange/main.c`:
  * `remove_TargetRequested` returns S_OK for any token. Stock Wine returned E_NOTIMPL.
  * `AreConcurrentOperationsEnabled` starts FALSE and keeps what is put. Stock Wine returned E_NOTIMPL.
  * `add_TargetRequested` is unchanged (a stub token): no drop operation raises TargetRequested here.
* Measured on Windows 11 (`tests/uwp/alpc/dragdrop-probe.cpp`, through `IDragDropManagerInterop::GetForWindow`): remove returns
  S_OK for the token handed out, for it again, and for a token never handed out, also after DestroyWindow.
  `AreConcurrentOperationsEnabled` starts FALSE and reads back what is put.
* Why: XAML of the Windows App SDK registers a drop target for a popup window (a menu flyout) and removes it when the popup
  closes. It fail-fasts when the removal fails.
* The upstream test already expected these results (its six todo_wine markers are removed).
* Tests: dataexchange, 32 tests, 0 failures on Wine x86_64 and i386.

## imm32: CtfImmTIMActivate, text services on window activation (UWP, Wine branch `claude/ctfimm-tim`, 2026-11-26)

* `dlls/imm32/imm.c`, `imm32.spec`: `CtfImmTIMActivate(hkl, activate)` was a bare `@ stub` (a call aborted the process). It now
  gives the calling thread an apartment (the existing implicit COM initialisation) and an active msctf thread manager
  (`TF_CreateThreadMgr` + `Activate`, loaded dynamically, kept until the thread's default IME window is destroyed, whatever the apartment: Windows 11 creates it in an MTA thread too and keeps it when the thread leaves the implicit STA for the MTA); with
  FALSE it does nothing; returns S_OK. The default IME window calls it on `IME_INTERNAL_ACTIVATE` (sent by win32u when a window of
  the thread is activated).
* Measured on Windows 11 (`tests/uwp/alpc/tsf-probe.c`, 64- and 32-bit): user32 calls `CtfImmTIMActivate(hkl, TRUE)` on the first
  activation of a window of the thread (SetForegroundWindow, SetFocus, SW_SHOWDEFAULT, WS_VISIBLE), not on SW_SHOWNOACTIVATE or for
  message-only windows; afterwards `TF_GetThreadMgr` returns the thread's manager. The 32-bit export takes two stack arguments.
  Wine now gives the same answers for all probe cases; Windows also creates `CicMarshalWndClass` / `MSCTFIME UI` and loads
  `TextInputFramework.dll`, which Wine's msctf does not have.
* Why: Notepad's (Windows App SDK) UI thread gets its text services this way inside `ShowWindow`. On its own this does not move
  Notepad further (lab b37), but it removes an abort for any caller and matches Windows.
* Blast radius: every thread that activates a window now loads msctf.dll and holds an activated thread manager (Windows does the
  same). Programs that create their own manager get the same per-thread object.
* Test: `dlls/imm32/tests/imm32.c` `test_CtfImmTIMActivate`. Lab: imm32 test x86_64 5600 / i386 5597 tests (with the MTA cases), 0 failures. msctf's
  `inputprocessor` test times out in the lab with and without the change.

## propsys: PSGetPropertyDescriptionListFromString; comdlg32: SetCollectedProperties (UWP, Wine branch `claude/save-dialog-props` 5230a26c, 2026-11-27)

* `dlls/propsys/propsys_main.c`: `PSGetPropertyDescriptionListFromString` (and the property system's method) returns an
  `IPropertyDescriptionList`: a `prop:` prefix in any case (otherwise `E_FAIL`), names separated by `;` and not trimmed, `*` and `~`
  before a name set `PDVF_SHOWONLYIFPRESENT` and `PDVF_HIDELABEL`, unknown names are left out with `INPLACE_S_TRUNCATED`, `GetAt` past
  the end gives `TYPE_E_OUTOFBOUNDS`. `System.Security.EncryptionOwners` (`VT_VECTOR | VT_LPWSTR`) joins the property table, and
  `IPropertyDescription::GetViewFlags` returns the flags (0 unless set by the list).
* `dlls/comdlg32/itemdlg.c`: `IFileSaveDialog::SetCollectedProperties` returns `S_OK` for any list, NULL too, as on Windows; the
  dialog shows no property fields, so the list is not kept.
* Why: Notepad (Windows App SDK) asks for `prop:System.Security.EncryptionOwners` and passes the list to `SetCollectedProperties`
  before it shows its Save As dialog; both returned `E_NOTIMPL`, so Ctrl+S released the dialog without showing it. Now Ctrl+S opens
  the dialog and Enter saves the file (lab: `Desktop\hello.txt`, 5 bytes).
* Tests: `dlls/propsys/tests/propsys.c` `test_PSGetPropertyDescriptionListFromString` (Windows 11: 1321 tests, 0 failures; Wine
  x86_64 and i386: 1301 tests, 0 failures); `dlls/comdlg32/tests/itemdlg.c` lost its `todo_wine` (1318 tests, 0 failures, both).
  Measured with `tests/uwp/alpc/proplist-probe.c` (WineExplorer branch `claude/uwp-notepad-strips3`).

## d2d1: private factory slot 4 combines two geometries (UWP, Wine branch `claude/d2d-private-combine` a962e817 on `claude/d2d-outline`, 2026-11-27)

* `dlls/d2d1/factory.c`: slot 4 of the private factory interface {6f72c0a2-6db7-46e9-9b62-b58a23f4928b} is
  `(mode, geometry1, transform1, geometry2, transform2, tolerance, &path)`: it combines the two geometries (the mode is a
  `D2D1_COMBINE_MODE`, each matrix transforms its own geometry) into a new path geometry the caller owns. Built for every
  architecture: 32-bit Windows 11 has the interface and the same slot 4 (same layout and results from a 32-bit probe). Wine still
  offers the interface on x86_64 only, because slots 5, 6 and 15 are measured there only.
* Why: once `Outline` works (the entry below), the Windows App SDK compositor calls slot 4 after slot 15 and reads the path it writes;
  the stub left it NULL and the compositor thread faulted on a NULL read (Notepad: a "Program Error" dialog before any input).
* Measured on Windows 11: wintrace on Notepad (the arguments, the 8th an output; the 5th a path geometry, the 3rd a rectangle
  geometry), then calls from `tests/uwp/alpc/d2d-slot4-probe.cpp`: union/intersect/xor/exclude of a 10x10 square and a square
  shifted by 5 give areas 150/50/100/50, a path geometry with refcount 1; the transforms move their own geometry.
* Test: `dlls/d2d1/tests/d2d1.c` `test_private_combine` (8 cases; it runs wherever the factory answers the interface, so on Windows
  of both architectures and Wine x86_64, and skips on Wine i386). Wine x86_64: 23642 tests, i386: 23380 tests, 0 failures. The same
  cases pass on 64-bit and 32-bit Windows 11 through `d2d-slot4-probe.cpp` (the whole d2d1 test isn't run on the host).

## d2d1: Outline, GetWidenedBounds, the rounded rectangle's figure, ellipse/rounded rectangle bounds (UWP, Wine branch `claude/d2d-outline` 354384c8, 2026-11-27)

* `dlls/d2d1/geometry.c`:
  * `Outline` for every geometry type: the geometry under the transform, united with itself by the combiner (`combine.c`), as filled
    closed figures of lines; the flattened figures if the combiner cannot take that many edges.
  * `GetWidenedBounds` for every type: the bounds under the transform, grown per axis by the transformed half stroke width (no miter
    extensions).
  * The rounded rectangle's `Simplify` (also used by `ComputeArea` and `Outline`) put its corner arcs on the wrong side of the
    rectangle (40x20 radius 4: bounds 0,-4-40,24 and area 815, Windows 0,0-40,20 and 785). It now builds the figure as Windows 11
    does, with normalised radii.
  * `GetBounds` for ellipses and rounded rectangles (were stubs), exact under a transform.
* Why: the Windows App SDK's in-process composition engine calls `Outline` and `GetWidenedBounds` for XAML shapes (Notepad's tab and
  status bars).
* Differences left: Windows keeps curves as Béziers in `Outline` and passes hollow figures through; Wine gives lines and leaves hollow
  figures out. The covered area and the bounds are the same.
* Test: `dlls/d2d1/tests/d2d1.c` `test_geometry_outline`, with values measured on Windows 11 by `tests/uwp/alpc/d2d-outline-probe.cpp`
  (WineExplorer branch `claude/uwp-notepad-strips3`). Wine x86_64: 23538 tests, i386: 23378 tests, 0 failures. The whole d2d1 test
  isn't run on the host (it switches display modes).

## server: the reply to a synchronous ALPC request goes to its thread only (UWP, Wine branch `claude/alpc-sync-reply` 74e1c977, 2026-11-27)

* `server/alpc.c`: a request sent with `ALPC_MSGFLG_SYNC_REQUEST` remembers its thread, and so does its reply. Only that thread
  receives the reply, and only that thread's wait finds the port signaled for it. Before, the reply made the port signaled for every
  waiter, including wait completion packets (which test the object with no waiting thread).
* Measured on Windows 11: on a waitable port (`ALPC_PORFLG_WAITABLE_PORT` 0x40000, which CoreMessagingXP uses for its connections)
  the port isn't signaled while nothing waits, and a wait completion packet on it doesn't fire for the reply to a synchronous request.
  A port without the flag is always signaled on Windows; Wine keeps "signaled when a message is queued" for those (unchanged).
* Why: CoreMessagingXP keeps a wait packet on its UI thread's ALPC port. Under Wine the packet fired for the reply its own synchronous
  call had already taken, and the dispatcher then waited forever in a receive. That cost Notepad its second timer tick and its page
  load in 4 runs of 5. With the fix: 2 of 2 (lab, prefix at 10.0.19045).
* Test: `dlls/ntdll/tests/alpc.c` `test_alpc_messages` connects a waitable client and checks the port and the packet around a
  synchronous request. Wine x86_64 and i386, and Windows 11 x64: 1840 tests, 0 failures.
* Follow-up (Wine branch `claude/alpc-sync-reply-dead` 44892941): if the thread that sent a synchronous request no longer exists
  when its reply is queued, the reply is queued as an ordinary one, so it doesn't sit in the queue until the port closes. Limits:
  a thread that exits after its reply was queued still leaves that reply until the port closes, and Windows wasn't measured for
  this case. Test: ntdll alpc test, Wine x86_64 and i386, 0 failures.

## ntdll: the version name win11_23h2, unused by default (UWP, Wine branch `claude/appdefaults-win11-23h2-off` 8a7764f9 on 98fccfd7, 2026-11-27)

* `dlls/ntdll/version.c`: a new version name `win11_23h2`. It is 10.0.22631, with the Windows 11 suite and product type (workstation)
  and no CSD. It can be selected with `HKCU\Software\Wine\AppDefaults\<exe>\Version` like the other names.
* Not set for any program. WineExplorer's shipped build is 10.0.19045, which is below 26100, so the Windows App SDK's CoreMessagingXP
  already takes the packet mode that works under Wine. An AppDefaults line for Notepad.exe (98fccfd7) was taken out again (8a7764f9):
  as shipped, it only made Notepad.exe report another version.
* What made Notepad's page load was the ALPC synchronous-reply fix (entry above), not the version.
* CoreMessagingXP's packet mode from 26100 on works since B230 (Wine `claude/b230-coremessaging-1175`, the completion list in the
  TEB): with the prefix at 26100 the probe `tests/uwp/alpc/cmxp-timer-probe.c` ticks at 64 and 32 bit and Notepad's page loads
  (6/6 launches, lab U1, 2026-12-05). So no `AppDefaults ... Version = win11_23h2` lines are needed if the shipped build is raised
  to 26100 or later; the earlier rule to add them is withdrawn. The version name stays, unused (it is tested, and the lab helper
  `tests/uwp/lab-helpers/notepad-fast.sh` uses it for comparison runs).
* Limits of that mechanism: AppDefaults match the file name only, so any program with that name gets the version (Wine's classic
  notepad.exe included). Keying by package isn't possible, because the version is fixed in `version_init`, before anything knows the
  process's package identity.
* Test: `dlls/ntdll/tests/rtl.c` `test_appdefaults_version` (Wine only): a copy of the test under a name with an AppDefaults entry
  reports 10.0.22631, and the parent does not. Lab u13, x86_64 and i386: 600368/600369 tests, 0 failures.

## inputhost: the input-site classes of the Windows App SDK's input component (UWP, Wine branch `claude/inputhost`, 2026-11-26)

* New module `dlls/inputhost` (a registered WinRT activation DLL) with the classes `Windows.UI.Internal.Input.InputSite` and
  `Windows.UI.Internal.Input.ActivationConfigurationInputObject`. Notepad's input thread (the application's own copy of the Windows App
  SDK's input component, as on Windows 10 where the system has none) creates a site per input window and ended in a fail fast when the
  class was missing. No metadata describes these classes: the class names and interface ids are the ones Windows answers, the interface
  and method names in `classes.idl` are ours, and the shapes were measured at the interface boundary with our own objects
  (`tests/uwp/alpc/inputsite-factory-probe.c`, `inputsite-create-probe.c`, `docs/uwp/DESIGN_INPUTSITE.md`).
* Wine follows Windows 10 (19045): the site factory answers `{8ca0442d-...}` (Windows 11 26300 serves `{73f80911-...}` to its system
  component and refuses the other). Creation takes the caller's host object, asks it for `{92179cc0-...}` and calls slot 9 of that for
  the composition input sink handle; no reference to the host is kept. Windows ends the process when the host refuses, Wine returns the
  host's error. The configuration object is created from a site and keeps two 32-bit settings.
* Not implemented: the other interfaces Windows lists on the two objects (`{e6414e4b-...}`, `{2cc67fbf-...}`, `{46cae093-...}` and more
  on the configuration object; refused with a FIXME, Notepad does not ask for them at start-up), and input delivery through the site.
* `tests/inputhost.c` passes on Windows 10 and Windows 11 in 32 and 64 bit and in Wine (x86_64; i386 built, its lab run lacked the
  32-bit registration view of a prefix that was not updated).
* `configure.ac` and `configure`: the module and its tests directory (two and three lines, by hand).

## windows.security.enterprisedata: ProtectionPolicyManager (UWP, Wine branch `claude/enterprisedata-ppm`, 2026-11-26)

* New module `dlls/windows.security.enterprisedata` (a registered WinRT activation DLL, like windows.security.authentication.onlineid) with
  the class `Windows.Security.EnterpriseData.ProtectionPolicyManager` and the second name `...ProtectionPolicyManagerPrivatePT` that Windows
  serves from the same statics (Statics and Statics2 only, partial trust; the policy-state queries answer ERROR_NOT_SUPPORTED there).
  A machine without enterprise data protection: no identity managed, nothing protected, every access allowed (values measured on
  Windows 11 with a probe; `tests/enterprisedata.c` passes on Windows 11 and in Wine, x86_64 and i386).
* `include/windows.security.enterprisedata.idl`: the statics, the instance interfaces, the enums. Parameters that name classes not defined
  there yet (audit info, network context, storage items) are `IInspectable *` (same layout).
* `configure.ac` and `configure`: the module and its tests directory (three lines each, by hand: autoconf 2.72 would rewrite the file).
* Why: the Windows App SDK based Notepad activates the class while it builds its status bar and stops initialising when the activation
  fails ("Failed to find library").

## user32, win32u: IsGUIThread (UWP, Wine branch `claude/isguithread`, 2026-11-26)

* `dlls/user32/message.c`: `IsGUIThread` was a stub that returned TRUE. It now asks win32u (`NtUserCallOneParam_IsGUIThread`, a
  Wine-private code in `include/ntuser.h`). `dlls/win32u/sysparams.c`: a thread counts as a GUI thread once it has session thread data
  (it used the shared queue, desktop or input data), a server queue handle, or after a conversion; `IsGUIThread(TRUE)` converts and
  returns TRUE. `dlls/user32/user_main.c`: the thread that loads user32 is converted. New field `gui_thread` in `user_thread_info`.
* Measured on Windows 11 (`tests/uwp/alpc/guithread-probe.c`): a new thread returns 0 until its first win32k call; GetSystemMetrics,
  GetDC, PeekMessage and CreateWindowEx each make it 1; `IsGUIThread(TRUE)` returns 1 without changing the last error. Wine now gives the
  same answers for all of these.
* Why: Windows App SDK's CoreMessagingXP asks `IsGUIThread(FALSE)` on each new dispatcher thread and sets up its private completion port
  and wait packets only when the answer is 0, as on Windows. With TRUE it took another path. Notepad's stall is not fixed by this alone.
* Blast radius: no Wine module called `IsGUIThread`; programs that ask now get FALSE on threads that have not touched user32 or gdi.
* Test: `dlls/user32/tests/msg.c` (`test_IsGUIThread`): main thread TRUE; a new thread FALSE twice, then TRUE after PeekMessage, or
  after `IsGUIThread(TRUE)`. Wine lab, x86_64 and i386: the new checks pass; the msg test's other 188 failures (focus, PrintWindow,
  window regions under Xvfb) are the same with and without the change.
* Follow-up (Wine branch `claude/isguithread-win32k` 46da8d46, 2026-11-27): Windows converts on the first win32k call of any kind
  (probe: RegisterClassW, GetClassInfoExW, CreateCompatibleDC, LoadCursorW, SystemParametersInfoW, GetKeyState and more all give 1).
  `dlls/win32u/sysparams.c` `set_gui_thread()`, called at the start of `NtUserRegisterClassExWOW`, `NtUserGetClassInfoEx`
  (`class.c`) and `alloc_dc_ptr` (`dc.c`), which do not touch the thread's queue or session data. Notepad's UI thread calls only
  RegisterClassW before CoreMessagingXP asks; it now gets TRUE as on Windows and registers its wake packet directly on its Init2
  port (no private port). Not counted (client-side in Wine): RegisterWindowMessageW, GetStockObject, GetDpiForSystem,
  SetThreadDpiAwarenessContext. Test: `msg.c` `is_gui_thread_first_call_proc` (RegisterClassW, GetClassInfoExW, CreateCompatibleDC
  on a fresh thread). Lab msg test: x86_64 188 failures (as before); i386 207 failures with and without the change, on identical
  lines (WM_COPYDATA, PrintWindow, focus, regions); none in the IsGUIThread tests.

## ntdll: a package's own DLL beats a builtin of the same name (UWP, Wine branch `claude/package-dll-load-order`, 2026-11-26)

* `dlls/ntdll/unix/loadorder.c`: in `get_load_order()`, for a native file outside the system directory, a file inside a package
  installation directory gets `native,builtin`. The directory is matched strictly: a component named `WindowsApps` (case-insensitive)
  with, directly below it, a component that parses as a package full name (five `_` separated fields, the resource id may be empty,
  a 13 character publisher id from the package manager's base32 alphabet). No substring match, no hard-coded publisher id, no registry
  or session reads. Order of precedence is unchanged: `WINEDLLOVERRIDES`, the AppDefaults and DllOverrides keys, then the
  program-as-module rule, then this rule, then the version heuristics.
* Why: the version heuristic gives a native Microsoft file the builtin first. Notepad ships its own `riched20.dll` (Office RichEdit,
  class `RichEditD2DPT`) that Wine's builtin lacks; Windows loads the package copy because it is not a known DLL.
* Blast radius: only DLLs in package folders whose name equals a Wine builtin: `riched20`, the VC runtime (`vcruntime140`,
  `msvcp140` and variants) and `d3dcompiler_47`. `system32`, `syswow64`, installers and other folders are unaffected. The builtin stays
  as the fallback, and `riched20=b` in the registry or `WINEDLLOVERRIDES` still forces it.
* Test: `dlls/kernel32/tests/loader.c` (`test_package_dll_order`): a stand-in native DLL with a Microsoft version resource, loaded by full
  path from two package folders and from non-package folders (not a package name, wrong parent, publisher id too short or with a
  letter outside the alphabet, four fields, below a sub-folder, `xWindowsApps`), and by bare name from a copy of the test program in the
  package folder. No `todo_wine`; passes on Windows 11 (x86_64 and i386, 0 failures) and in Wine x86_64 (0 failures; 3 before the change).
  The i386 run in Wine fails the same 70 pre-existing cases with and without the change (73 before).
* Design: `docs/uwp/DESIGN_PACKAGE_DLL_LOAD_ORDER.md`.

## services, sechost: SERVICE_CONFIG_FAILURE_ACTIONS (B105, 2026-11-25)

Wine branch `claude/b105-failure-actions` (9a0dd03a). Stock Wine accepted `ChangeServiceConfig2W(FAILURE_ACTIONS)`
with a FIXME and stored nothing, and `QueryServiceConfig2W` answered `ERROR_INVALID_LEVEL`.

- `programs/services/services.c`, `services.h`: the service entry keeps the reset period, the actions, the reboot
  message and the command. They are loaded from and saved to the service's key as Windows does (measured on Windows
  11, Spooler): `FailureActions` (REG_BINARY: a SERVICE_FAILURE_ACTIONS header of five 32-bit fields: reset period,
  two unused pointer slots, the count, the offset 20; then the SC_ACTIONs), `RebootMessage`, `FailureCommand`. When a
  running service's process ends, the failure is counted (the count restarts once the reset period has passed since
  the last failure) and the action for it is taken, the last one repeating: a restart after its delay (a threadpool
  timer); running the command and rebooting are FIXMEs.
- `programs/services/rpc.c`: `svcctl_ChangeServiceConfig2W` sets them (NULL strings unchanged, empty ones removed;
  NULL actions leave the actions and the reset period alone; a restart action needs `SERVICE_START` on the handle;
  an unknown action type is refused); `svcctl_QueryServiceConfig2W` answers in a pointer-free wire layout;
  `svcctl_StartServiceW` refuses a service marked for delete (`ERROR_SERVICE_MARKED_FOR_DELETE`, as Windows), so a
  deleted service is not started again. Not in `service_start_process`: services.exe's own winedevice hosts are
  marked for delete when they are made and then started (a check there stopped every driver, batch 1137).
- `include/wine/svcctl.idl`: that layout, `struct service_failure_actions`.
- `dlls/sechost/service.c`: `QueryServiceConfig2W` turns it into the caller's `SERVICE_FAILURE_ACTIONSW`.
- Test: `dlls/advapi32/tests/service.c` `test_failure_actions` (set, query, the registry layout, strings, removal,
  the access rule). Not run on Windows (it needs an administrator).

## server: Windows' descriptors on the system role's tokens, and Windows' rule for opening a token (R7 of SESSION0_SPLIT_REVIEW.md, 2026-11-24)

Measured black box on Windows 10 (the lab VM, 2026-11-24): `OpenProcessToken` for each right from an elevated
administrator, and the tokens' descriptors read as SYSTEM.

- A service's token (svchost as SYSTEM, LocalService or NetworkService; spoolsv): `O:<account>G:<account>`, SYSTEM all,
  OWNER RIGHTS read control, the service's own SID (S-1-5-80-...) all, Administrators `TOKEN_QUERY` only.
- The token of a system process that is not a service (wininit, services, lsass, winlogon, smss, csrss): `O:BAG:SY`,
  SYSTEM all, Administrators assign, duplicate, impersonate, query, query source and read control.
- A user's token: the user and SYSTEM all, the logon SID assign, duplicate, impersonate, query, query source and read
  control, Administrators `TOKEN_QUERY`. On Windows 11 a standard user cannot open a service's process at all.

Changes:
- `server/token.c` (`token_protect_system`, `create_service_token`), `server/process.c`, `server/sysrun.c`: the tokens
  of the system role get these descriptors. Services get the first kind: `services.exe` asks `create_service_token` for
  each service, LocalSystem ones too. Wine's tokens have no per-service SIDs, so the account itself has the service
  SID's ACE: a LocalService service may open another LocalService service's token. OWNER RIGHTS is left out, since the
  account has all rights already. The launcher's system programs (`services.exe`, `wineboot`, `wexelevate` and
  `winedevice` as roots) and session 0's own programs get the second kind. The mandatory label is kept.
- `server/process.c`, `server/token.c` (`token_keep_descriptor`): a new process's primary token keeps the owner, group,
  DACL and mark of the token it was made from, when that token has Windows' descriptor (the mark `windows_sd`). So a
  service's process keeps its service descriptor. Other copies (impersonation copies, `DuplicateTokenEx`) keep the
  default DACL that comes with their label, as before. An attempt to give every copy the descriptor broke T1 (session
  0 did not start), ALPC (a limited server could no longer read its elevated client's identification token) and the
  lab's token issue. On Windows an elevated token's DACL also gives the logon SID read and impersonate rights.
- Open, from the Codex review (B99 route 1): a limited process can open an elevated client's impersonation copy in a
  SYSTEM service for `TOKEN_QUERY` and upgrade the handle with `DuplicateHandle`, since the copy's DACL grants its user
  everything. Windows grants such rights too, and stops the misuse at impersonation: a thread gets only an
  identification token of a token that is elevated while its process is not. That cap is B99 route 2's fix
  (`security_set_thread_token`, branch `claude/b99-impersonation-cap`), which closes route 1 too.
- `server/token.c` (`open_token`): while elevation is enforced, the limited query right on the process or thread opens
  a token marked `windows_sd` (the system role's, and elevated primary tokens, `token_protect_elevated`), and its DACL
  decides, as on Windows. Every other token keeps the rule from before: the limited right opens it for reading only.
  That includes tokens with a DACL. Most tokens have the default DACL that came with their label, which gives their
  user full control, and an elevated client's impersonation copy has one too. Codex review: an earlier version relaxed
  the rule for any token with a DACL, which let a limited process take an elevated client's impersonation token from a
  thread of a SYSTEM service.
- Effect: users can no longer query the system role's tokens (Windows gives them nothing either). An administrator can
  query a service's token only (before: anything, with the full query right), and can still duplicate
  `services.exe`'s, as on Windows.
- Effect on Task Manager: a standard user's Task Manager no longer shows the user names of the system role's processes.
  It reads them with `TOKEN_QUERY` (`programs/taskmgr/perfdata.c`).
- Not done: Windows' descriptor on users' own tokens. They keep the old rule.
- Tests: `scripts/test_sysrun_server.sh` c3, with the roles probe's new modes `token-rights` and `admin-token-rights`.
  The service token checked is PlugPlay's, a service of the session; the WexSvc* test services run in session 0.

## server: an enabled SeImpersonatePrivilege wins over the integrity cap; lowering a token disables it (B99 correction, B284, 2026-12-15)

Wine branch `claude/impersonation-privilege-order` (off development 0b010a30). Measured on Windows 10
(`Copilot-Win10-B`, two elevated runs with our own probe, a SYSTEM client from one `schtasks /ru SYSTEM`):

| Row | Server | Path | Level |
| --- | --- | --- | --- |
| A | elevated administrator (High, SeImpersonatePrivilege enabled) | `SetThreadToken`, SYSTEM's impersonation token | 2 (impersonation) |
| B | the same | `ImpersonateNamedPipeClient`, SYSTEM client | 2 |
| C | a Low copy of the same token (B99's shape) | `SetThreadToken`, its High parent's token | 1 (identification) |
| D | the same copy, before and after `SetTokenInformation(TokenIntegrityLevel)` to Medium or Low | — | SeImpersonatePrivilege and SeDebugPrivilege enabled before, disabled after; SeChangeNotifyPrivilege stays enabled |
| E | a Low copy (its own token, a duplicate, and the High parent adjusting the copy) and a Medium copy: `AdjustTokenPrivileges` enabling a privilege | — | SeImpersonatePrivilege, SeDebugPrivilege and SeBackupPrivilege: success with `ERROR_NOT_ALL_ASSIGNED` (1300), and they stay disabled. SeShutdownPrivilege: enabled. Raising the copy back to High fails |
| F | the Low copy after E | `SetThreadToken` and `ImpersonateNamedPipeClient` of its High parent | 1 |
| H | an AppContainer token from the elevated administrator's (`NtCreateLowBoxToken`) | — | Low, 2 of 24 privileges kept: SeChangeNotify enabled, SeIncreaseWorkingSet disabled and enablable; the rest absent |
| G | every privilege of the elevated administrator's token and of SYSTEM's token (SYSTEM from a one-shot `schtasks /ru SYSTEM`, removed after), on a fresh System, High, Medium and Low copy each: `AdjustTokenPrivileges` enabling it | — | table G below |

Table G (Windows 10, `Copilot-Win10-B`). "yes" means the privilege is enabled with error 0. "no" means the call
succeeds with `ERROR_NOT_ALL_ASSIGNED` (1300) and the privilege stays disabled. Every privilege enables at High and at
System; SYSTEM's token lowered to High gives the same result as its own System level.

| Privilege | Medium | Low |
| --- | --- | --- |
| SeTcb, SeTakeOwnership, SeLoadDriver, SeBackup, SeRestore, SeDebug, SeImpersonate, SeDelegateSessionUserImpersonate | no | no |
| SeAssignPrimaryToken, SeLockMemory, SeIncreaseQuota, SeSecurity, SeSystemProfile, SeSystemtime, SeProfileSingleProcess, SeIncreaseBasePriority, SeCreatePagefile, SeCreatePermanent, SeShutdown, SeAudit, SeSystemEnvironment, SeRemoteShutdown, SeManageVolume, SeCreateGlobal, SeTimeZone, SeCreateSymbolicLink | yes | no |
| SeChangeNotify, SeUndock, SeIncreaseWorkingSet | yes | yes |

The lowering itself follows the same table. Enabled in the administrator's token before lowering: SeChangeNotify,
SeImpersonate and SeCreateGlobal. After lowering to Medium, SeImpersonate is disabled and SeCreateGlobal stays
enabled. After lowering to Low, both are disabled. SeChangeNotify stays enabled at both. SYSTEM's enabled privileges
behave the same way: SeTcb, SeDebug and SeImpersonate are disabled at Medium, while SeLockMemory and SeAudit stay
enabled there. Neither token holds SeCreateToken, SeRelabel, SeMachineAccount, SeSyncAgent, SeEnableDelegation or
SeTrustedCredManAccess, so those could not be measured.

So the two paths behave the same, and with the privilege enabled the integrity cap does not apply. B99's Low copy got
identification because the lowering had disabled the privilege. The earlier entries said "privilege enabled" for that
copy; that was wrong, and so was the order they put in.

- `server/token.c` (`token_impersonation_level`, so pipe servers, ALPC and RPC; and `security_set_thread_token`,
  so `SetThreadToken` and `ImpersonateLoggedOnUser`): the server's enabled SeImpersonatePrivilege is checked first and
  gives the client's level. Without it, a client of higher integrity, or an elevated client of a server that is not
  elevated, gives identification, as before.
- `server/token.c` (`privilege_allowed_at`, table G): which privileges a token of a given integrity level may
  enable. `token_adjust_privileges` uses it (the reviewer's blocking finding on b6b361a0, rows E to G): a privilege
  the level does not allow is not enabled. The call succeeds with `STATUS_NOT_ALL_ASSIGNED`, and disabling is
  always allowed. `set_token_integrity_level` uses it too: lowering disables the enabled privileges the new level
  does not allow. Without this, a Low copy could enable SeImpersonatePrivilege again on its own token or on a
  duplicate and, now that the privilege comes first, get impersonation of its High parent: a Low-to-High escape
  that B99's old order did not have. Six privileges could not be measured, because neither measured token holds
  them: SeCreateToken, SeRelabel, SeMachineAccount, SeSyncAgent, SeEnableDelegation and SeTrustedCredManAccess. They
  are refused below High. The reviewer accepted that choice (fail closed); it is not a measurement.
- `server/token.c` (`token_assign_label`, the reviewer's last finding): every lowering goes through it. That covers
  `set_token_integrity_level`, the AppContainer token of `create_lowbox_token`, and filtered and session tokens.
  So the privileges the new level does not allow are disabled on every path; before this, an AppContainer token
  made from an elevated token kept SeImpersonatePrivilege enabled at Low.
- `server/token.c` (`create_lowbox_token`, row H): an AppContainer token keeps only SeChangeNotifyPrivilege and
  SeIncreaseWorkingSetPrivilege; every other privilege is removed. Measured on Windows 10: `NtCreateLowBoxToken`
  from an elevated administrator's token with 24 privileges gives a Low token with 2, SeChangeNotify enabled and
  SeIncreaseWorkingSet disabled (enabling it works). Wine's administrator token does not hold
  SeIncreaseWorkingSetPrivilege (an older difference, not changed here), so its AppContainer tokens have only
  SeChangeNotify. Raising the level re-enables nothing. Wine
  `claude/impersonation-privilege-order`.
- Route 4's case (a Low server holding SeImpersonatePrivilege impersonating a Medium client) stays closed by the
  lowering: a Low process made by lowering a token has the privilege disabled. A Low token made any other way with
  the privilege enabled would now impersonate. That follows row A's rule, but a Low server holding an enabled
  privilege was not measured.
- Tests: `dlls/advapi32/tests/security.c`. `test_impersonation_cap` (SetThreadToken and ImpersonateLoggedOnUser from
  a Low copy) still gives identification. The new `test_impersonation_cap_pipe` covers the pipe path: a server run
  with a copy lowered below the test's own level gets identification of the test's client, and the privilege states
  after the lowering are checked. It also covers rows E and F: the lowered child tries to enable the privilege on its
  own token and on a duplicate, and the parent tries it on the lowered copy. Each expects `ERROR_NOT_ALL_ASSIGNED`
  with the privilege still disabled, then identification by `SetThreadToken` of the parent's token and through the
  pipe. With the refusal switched off, those checks fail (enabled, level 2 by both paths). `test_privilege_levels`
  checks table G on Medium and Low copies for 17 of the privileges (each class). `test_lowbox_privileges` (elevated
  runs only) covers an AppContainer token made from the test's own token. It checks the kept and removed privileges,
  that SeImpersonatePrivilege cannot be enabled, and identification by `SetThreadToken` of the parent's token from a
  child running with the AppContainer token. Suite `s0_reverse` T4: the elevated administrator's server gets level 2 from session
  0's SYSTEM client, while the filtered and standard users' servers get 1.

## server: no way up from a copy of a token of higher integrity (B99 part 2: route 3 and pipe servers, 2026-11-24)

Measured on Windows 11 with our own program: a Low process's `CreateProcessAsUser` with a primary copy of its Medium
parent's token fails with `ERROR_PRIVILEGE_NOT_HELD`; one with a copy of its own token works. Found by the Codex review
of part 1, both older than it.

- `server/token.c` (`token_check_assign_primary`, used by process creation and `NtSetInformationProcess`
  (`ProcessAccessToken`)): a token of the caller's lineage no longer needs `SeAssignPrimaryTokenPrivilege` only when it
  gives no more than the caller has: not a higher integrity, not elevated while the caller is not. A Low process's token
  is a copy of its Medium parent's, so the parent's token had its lineage, and a Low process could start a Medium
  process or take the Medium token as its own (route 3).
- `server/token.c` (`token_impersonation_level`, pipe servers and ALPC, and so RPC): a client of higher integrity than
  the server gives identification, also when the server holds `SeImpersonatePrivilege`. Before, the privilege was
  checked first, so a Low server holding it could impersonate a Medium client. Part 1's entry below said pipe servers
  already had the integrity check; they had it only without the privilege. (Corrected 2026-12-15, entry above: the
  enabled privilege wins, as before this change; the lowering disables it.)
- Tests: `scripts/sysrun_roles_probe.c` `low-child` (suite c3, under enforcement): a `TOKEN_QUERY` handle of the Medium
  parent's token, upgraded with `DuplicateHandle`, impersonates at identification level only, and is refused as a new
  process's or this process's primary token. `dlls/advapi32/tests/security.c` `test_impersonation_cap` now upgrades a
  `TOKEN_QUERY` handle too, so that it works under enforcement (the limited right opens only for reading there).

## server: a thread cannot impersonate a token of higher integrity (B99 route 2, 2026-11-24)

Measured black box on Windows 11 with our own program, at Low integrity, against a Medium process of the same user. The
Low process may open the process with the limited query right and its token with `TOKEN_QUERY`, `TOKEN_DUPLICATE`,
`TOKEN_IMPERSONATE` and `TOKEN_ASSIGN_PRIMARY`, but not `TOKEN_ADJUST_DEFAULT`. It may also upgrade a `TOKEN_QUERY`
handle the same way with `DuplicateHandle`, and make a `SecurityImpersonation` copy. But `SetThreadToken` with the copy,
and `ImpersonateLoggedOnUser` with the primary token, give its thread an identification-level token. An AppContainer
process cannot open the Medium process at all.

- `server/token.c` (`security_set_thread_token`): a token of higher integrity than the thread's process goes to the
  thread as an identification-level copy, also when the process holds `SeImpersonatePrivilege`. So does an elevated
  token while the process is not elevated, when the process lacks that privilege. On Windows 10 a Low copy of an
  elevated administrator's token also got only identification from its High parent (that copy's privilege was
  disabled by the lowering, not enabled as written first; corrected 2026-12-15, entry above). This is the integrity part of `SeTokenCanImpersonate`, as pipe servers already get it
  (`token_impersonation_level`). Before, a Low integrity process (a sandbox) could impersonate its user's Medium
  token. The other-user part is left to the pipe servers, since Windows lets a process impersonate a token it got
  from `LogonUser`.
- Not changed: the token rights (Windows grants them too) and AppContainer process isolation (Wine's process objects
  have no descriptor; a known gap).
- Test: `dlls/advapi32/tests/security.c` (`test_impersonation_cap`): a Low integrity child of the test opens its
  parent's token and checks that both ways of impersonating it give an identification token.

## Wine branch `claude/notepad-text`: what Notepad (Windows App SDK) needs for its text and its compositor (UWP, 2026-11-24)

From the UWP track's Notepad work, on Wine 035c3f1e. Basis of every private interface: black-box measurement on Windows 11
([WINAPPSDK.md](uwp/WINAPPSDK.md), [HANDOFF_NOTEPAD.md](uwp/HANDOFF_NOTEPAD.md)); private interfaces are 64-bit only where
32-bit is not measured. Wine tests named per commit.

- `dlls/kernelbase/loader.c` (769c742f): FindResourceExW falls back to the MUI satellite (`<dir>\<lang>\<file>.mui`) of a
  language-neutral module; LoadResource reads from the satellite (a cache keyed on module, timestamp and size).
- `dlls/d3d11` (f9d6992b): GetCreationFlags returns the device's flags; the private compositor interface `{26c5dc23-...}`
  (slots 3, 6, 7, 8, 12 return S_OK; others raise the stub exception).
- `dlls/uxtheme`, `include/uxtheme.h` (6c858440): GetThemeAnimationProperty, GetThemeAnimationTransform,
  GetThemeTimingFunction.
- `dlls/dwrite` (fd3073ea, d3c68238): per-range font axis values in layouts, AddMappings, MapCharacters with axes, a
  private analyzer interface; a slant of 10 degrees or more counts as oblique (DWriteCore specification, MIT).
- `dlls/d2d1` (baf1ba39, 2c99cebe, 538ed9bc, d93082c0): the device context's private interface `{2ea67ed7-...}` (slot 12
  makes a bitmap on a source's surface); CombineWithGeometry for all geometries (new `combine.c`, test
  `test_combine_geometry`); the factory's private slot 15 creates a device; the device's private interface
  `{46fdbfea-...}` (slot 5; test `test_device_private`).
- `dlls/dxgi` (bf95d1e0, b7d45af7): IDXGIDevice3 EnqueueSetEvent; occlusion status events (set at once, cookies from 1).
- `dlls/dcomp` (7222bb3d, 8eccd313): visual private slot 35, desktop device private method 45;
  DCompositionWaitForCompositorClock (a 60 Hz clock), DCompositionGetFrameId, DCompositionBoostCompositorClock.
- `dlls/win32u` (5d85732a, aea4289c): NtGdiDdDDIQueryAdapterInfo answers KMTQAITYPE_ADAPTERTYPE (render and display);
  NtUserEnableMouseInPointerForThread turns pointer messages on for the calling thread.
- `dlls/msctf` (8f66f34e): RegisterHandwritingInputRoutingCallback.
- `include/d3d11shader.h` (28805e76): D3D_RETURN_PARAMETER_INDEX.
- `dlls/d3dcompiler_43` (0ab90a38): new `library.c` with D3DLoadModule (shader libraries: LIBF/LFS0/LIBH, measured on
  libraries of our own), module instances, function linking graphs and ID3D11Linker::Link (inlines the library functions;
  ISGN/OSGN/SHEX through vkd3d's DXBC writer); `linker.c` calls it; D3DLoadModule moves out of `compiler.c`;
  `library.c` added to the d3dcompiler_43 and _47 makefiles. Test `test_linker` (hlsl_d3d11.c, with a render check),
  0 failures on Windows 11 and on Wine (64- and 32-bit). Gaps: one immediate constant buffer per linked shader, no RDEF
  in linked shaders, AddClipPlaneFromCBuffer, D3DReflectLibrary.
- `dlls/d2d1/bitmap.c` (01af4686): a surface made by IDXGIResource1::CreateSubresourceSurface reaches its texture through
  IDXGISurface2::GetResource (test `test_subresource_surface`).
- Review fixes (Session 0 review, on top of 01af4686): `dlls/d3dcompiler_43/library.c` (3e935e19) hardened against bad
  libraries and graphs (test `test_linker_invalid`); `dlls/d2d1` (bdccafd9) factory slot 15 x86_64 only, CombineWithGeometry
  classifies against the split outlines and gives D2DERR_BAD_NUMBER for NaN, infinite or huge coordinates, subresource
  surfaces other than index 0 fail, slot 12 checks; `dlls/dxgi` (d87184fd) event handle checks (codes measured) and a
  bounded EnqueueSetEvent wait (test `test_occlusion_status`); `dlls/dwrite` (12926f81) NULL checks;
  `dlls/kernel32/tests/resource.c` (651198ff) the test of the MUI satellite fallback of 769c742f, whose message still
  says "not yet tested" (history not rewritten).
- Re-check fixes (on top of 651198ff): `dlls/d3dcompiler_43/library.c` (a7274fb5) constant buffer declarations need
  their four tokens before merging, function checksums are checked as on Windows (test `test_linker_malformed`, the
  DXBC checksum after vkd3d-shader's checksum.c); `dlls/d2d1` (9a2ac97d) **stock code**: `geometry.c`
  `d2d_geometry_flatten_cubic` ends on a NaN deviation and at a depth of 16 (it recursed without end on NaN control
  points), CombineWithGeometry checks the transform and bounds before Simplify and limits the pieces, the private
  factory interface {6f72c0a2} only on x86_64; `dlls/dxgi` (59703e4c) EnqueueSetEvent returns
  DXGI_ERROR_DEVICE_REMOVED without waiting after a query that never completed.
- Follow-ups to the review notes (branch claude/notepad-followups, on top of 59703e4c): `dlls/dxgi` (d0f63afb) the
  device keeps the timed-out query and works again once it completes (one long stall is not a device loss); `dlls/d2d1`
  (be98257e) CombineWithGeometry stops collecting edges at its limit of 16384 instead of after storing them all;
  `dlls/kernelbase/loader.c` (104c04bc) the MUI satellite fallback also covers LOAD_LIBRARY_AS_DATAFILE modules (path
  from the mapping (drive and UNC paths only, 9a890915); the satellite freed with the module), measured on Windows 11, and
  `test_mui_satellite` checks a data-file load, which Windows 11 runs too. 9a890915 (review K1-K5): an image module's
  satellite is freed when FreeLibrary unmaps it; stale satellites are freed outside the lock; the test covers
  DATAFILE_EXCLUSIVE and IMAGE_RESOURCE too and checks that the satellite's file is released (Windows 11: 0 failures).
- `dlls/dcomp/device.c` (2c72ac3a, branch claude/notepad-commit-go): IDCompositionDevice::CreateSurface makes a surface
  through the implementation the other device interfaces share (it was a stub); test in `test_surface_suspend_scroll_virtual` (dcomp.c), which
  also checks that a surface refuses IDXGISwapChain1, as on Windows 11.
- `dlls/d2d1/device.c` (65a01349, claude/notepad-commit-go): slot 7 of the context's private interface {2ea67ed7} sets the
  target (measured; a bitmap without the target option fails the next draw with D2DERR_INVALID_TARGET, as SetTarget
  does), slot 15 succeeds; test in `test_device_private`. `dlls/dcomp/device.c` (13a303b3, 9abfb647): Commit is traced;
  private methods 45/46 count the device's successful Commits (0 on a fresh device; Windows 11 reads 0 or 1); test in
  `test_shared_visual` (x86_64); OpenSharedObject answers E_INVALIDARG for an unsupported interface, as Windows 11 does.
- `dlls/d2d1/device.c`, `d2d1_private.h` (97ee7765, ae84aee8, branch claude/notepad-d2d-slot15): slot 15 of the context's private
  interface {2ea67ed7} queues an object of the caller (one reference); slot 3 of each queued object is called without
  arguments, in order, with the target it was queued for bound and viewport and scissor covering it, then the object is
  released; a failure is the EndDraw result (measured on Windows 11: `tests/uwp/alpc/d2d-ctx-slot15-probe.cpp`, where
  Windows calls them at Flush/EndDraw). Wine draws at once, so the queue runs before the context's next draw, at a target
  change, Flush and EndDraw, which keeps Windows' order, and clears the Direct3D state after them. A second BeginDraw keeps
  the queue; objects queued during EndDraw's run and those left at release are released uncalled (all measured). The lifted
  compositor draws its sprites that way. Test
  `test_context_private_queued_draw` (d2d1.c, x86_64, d3d11).
- `server/protocol.def` (`set_queue_completion`), `server/queue.c`, `server/completion.c`, `server/file.h`,
  `dlls/win32u/message.c`, `main.c`, `window.c`, `sysparams.c`, `ntuser_private.h`, `win32u_private.h`, `win32u.spec`,
  `win32syscalls.h` (regenerated), `include/ntuser.h`, `dlls/user32/user32.spec` (ordinals 2669 and 2670), test
  `test_core_messaging_completions` in `dlls/user32/tests/msg.c` (Wine branch claude/win32u-coremessaging-iocp2):
  `NtUserInitThreadCoreMessagingIocp2` and `NtUserDrainThreadCoreMessagingCompletions2`, as measured on Windows 11
  (`tests/uwp/alpc/cmq-probe.c`). The first Init2 call of a thread creates an IoCompletion port that the thread's message
  queue owns (new server request `set_queue_completion`; the handle is protected from close) and registers the window;
  later calls with other windows return the same handle. A packet on the port wakes the owner's message waits through a new
  internal queue bit (QS_COMPLETION, next to QS_DRIVER, not part of any wake or changed bits, so no QS_* status changes and no
  other thread wakes); the wait takes one packet and sends window message 0x60 to every registered window in the thread
  (wparam 8 and lparam the packet's APC context when that is not zero, wparam 3 and lparam 0 when it is; the key, status and
  information are not passed), nested waits and the wait for a SendMessage reply included (all measured), and returns as for
  input; Drain2 does the same for one packet. `NtUserPostMessage` of message 0x60 (any window of any thread, measured) also
  queues a notification with the original parameters as a sent message (a window of the posting thread sees it inside the next
  message retrieval, in order behind the sent messages already queued, never inside PostMessage) and queues a copy with
  0x80000000 set in wparam; SendMessage and SendNotifyMessage deliver it once. `NtUserScheduleDispatchNotification` (user32
  ordinal 2582) queues a sent message 0x60 with wparam 0 and lparam 0 for the window (measured: QS_SENDMESSAGE until the next
  retrieval, InSendMessageEx 0; on Windows it arrives after the posted copy, here in queue order). Branch
  claude/win32u-coremessaging-iocp2 (05d70cdc, a205b304, merged with 25f4e297). A window leaves the list when destroyed; the thread's port is
  unprotected and closed at thread detach. Superseded for batch 1175 by `claude/b230-coremessaging-1175` (the server creates
  the port with `create_queue_completion` and closes it when the thread ends; see the B230 entry at the top). Not replicated: the packet with key 0 and APC context 0xffffffff80000001 that
  Windows leaves in the port after a drain (not understood; Drain2 writes nothing through its pointer arguments, measured).
  The 32-bit entries (and their wow64win thunks) have the same arguments but they are not measured on 32-bit Windows.
  Notepad's CoreMessagingXP takes this path from Windows build 26100 (a Windows 10 build takes its own thread and ALPC path).
- Not in this batch (branch claude/notepad-commit, waiting for a design sign-off): `dlls/dcomp/device.c` (7f2fe720)
  shared visual handles are matched by kernel object; a target opened from one is a portal whose committed root is
  composed inside the shared visual; devices showing a changed portal redraw their committed scenes. cedb07b0:
  `test_shared_visual_portal`; the shared handle is a named event with a Wine prefix, and OpenSharedObject opens only
  those (E_HANDLE otherwise, as Windows 11).
- `dlls/dcomp/device.c`, `tests/dcomp.c` (82f9cc65, branch claude/notepad-portal, on 7f2fe720/cedb07b0 and the K4 notes):
  the signed-off portal snapshot design (`docs/uwp/PORTAL_SNAPSHOT_DESIGN.md`, with the measured differences at its top).
  - Shared handles are unnamed events in a process-local registry; an object opens as a target once and as one visual at a
    time on its first device (Windows 11: E_ACCESSDENIED).
  - Portal devices publish immutable snapshots (surfaces only, nested portals flattened). Viewers read them without
    another device's lock and keep them while their scene shows them. Redraws republish and propagate once per device.
  - A surface's last Release takes no lock.
  - Tests: `test_shared_visual_portal_cases` (passes on Windows 11).

## server: the system role fields of a new process initialized (B112, 2026-11-25)

Wine 83c82756b7a (branch `claude/edge-signin-stacking`). Our code only (the fields are ours).

- `server/process.c` (`create_process`): `sysrun_protected`, `sysrun_account` and `sysrun_pending` start at 0.
  `sysrun_process_created` sets them only for the system role's processes; any other process kept the bits of the
  freed object its memory came from, so its threads could get a service's descriptor (`protect_object`, measured:
  SYSTEM and NETWORK SERVICE full control, the user no entry) and it could not open its own threads.
- Effect: Gecko's JavaScript runtime opens its own thread with get/set context and suspend/resume rights and aborts
  when it cannot (`###!!! ABORT: new XPCJSRuntime failed to initialize`, then the deliberate write to 0 in
  mozglue.dll), so Internet Explorer crashed at start. With the fix both architectures open their own threads with
  every right and IE keeps running with Gecko loaded (build tree, plain prefix, 64- and 32-bit).
- Tests: `advapi32:security` has the same 10 failures with and without the change (run as root). No Wine test is
  added: whether the bits were set depended on which freed object the memory came from.

## server: hardening after the B112 field audit, and B106 (2026-11-25)

Wine `claude/server-init-hardening` (b2fc74c2, 0b4256f8, 862b4bed, faa81a3e), batch 1137. Our code only.

- `server/process.c`: the E1 lab token ids (`e1s6_token_id`, `e1s6_modified_id`) start at 0.
- `server/named_pipe.c`: a new pipe end's `client_pid`, `server_pid` are 0 and its client session is
  `PIPE_SESSION_UNKNOWN`. `ClientSessionId` answers `STATUS_NOT_FOUND` while unknown (a local opener without a token,
  a bridged client without a session). A disconnect clears the client's pid, lease and session.
- `server/sysrun.c`: `set_egid()` blocks all signals around `setegid` and `set_not_dumpable()` (and keeps `errno`),
  used by `sysrun_init`, `sysrun_raise` and `sysrun_drop`, so a SIGQUIT the user sends arrives after the dumpable
  window (B106). `sysrun_main_image` acts on a pending role only when the system role is enabled.
  (A latch of the role at the end of `init_registry` was taken out again in batch 1137: a new prefix's server would
  read it as off for good; KNOWN_BUGS B115.)

## ntdll: FSCTL_SET_ZERO_DATA (B110, 2026-11-25)

Wine 7217a7389b7 (branch `claude/edge-signin-stacking`), pinned on the owner's word without an update hold (see the
effect).

- `dlls/ntdll/unix/file.c` (`NtFsControlFile`, new `zero_file_range`): the range is deallocated with
  `fallocate(FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE)`, or written with zeros where the file system does not
  support that; a range past the end does not extend the file; a short buffer or a reversed range is
  `STATUS_INVALID_PARAMETER`; the handle needs `FILE_WRITE_DATA`. It went to the server before and failed with
  `STATUS_NOT_SUPPORTED`. `include/winioctl.h`: `FILE_ZERO_DATA_INFORMATION`.
- Test: `dlls/ntdll/tests/file.c` (`test_set_zero_data`: the error cases, a plain and a sparse file, the size, a
  read-only handle). It passes in Wine 64-bit and 32-bit, and on Windows 11 26300 (VM `WinRef-EFR`) with both
  architectures.
- Effect: Chromium's setup can zero ranges of its sparse differential update archive. Not checked end to end. This
  also lets Edge Update update the `webview2`, `edge` and `copilot` components past their pins: the failure of these
  updates was the only thing that held them. An update probably makes the components' verification fail (it checks
  the pinned version's folder). A hold on those updates is still to do.

## ntdll, server, wow64: ProcessCommandLineInformation (B108, 2026-11-24)

Wine 0ec8719014e (branch `claude/edge-signin-stacking`).

- `server/process.c`, `process.h`, `protocol.def` (new request `get_process_command_line`, protocol 994): a process
  keeps the command line of the startup data it was created with (`cmdline`, `cmdlinelen`); the request answers it
  with `PROCESS_QUERY_LIMITED_INFORMATION`, as Windows 8.1 and later do, and reads it from the PEB (PEB64,
  `RTL_USER_PROCESS_PARAMETERS64`) for a process started without startup data. Reading the memory is not enough
  alone: a limited handle has no `PROCESS_VM_READ`, and the system role's setgid launcher makes a session's elevated
  processes not dumpable, so their own server cannot read them.
- `dlls/ntdll/unix/process.c` (`NtQueryInformationProcess`, `ProcessCommandLineInformation`): UNICODE_STRING plus
  the string, `STATUS_INFO_LENGTH_MISMATCH` with the needed size; `dlls/wow64/process.c` converts it as for the
  image name.
- Test: `dlls/ntdll/tests/info.c` (`test_query_process_command_line`: the own command line, a suspended child opened
  with the limited right, a too small buffer, a handle without query rights); `ntdll:info` passes 64-bit and 32-bit.
- Effect (B108): the Edge enterprise MSI installed as SYSTEM in session 0 (the components' way) on a clean image no
  longer makes Edge Update uninstall itself; it did before. A program that runs the MSI itself, elevated, still does
  (the install chain is the user's there, the updater's service SYSTEM in session 0).
- Building: a new request renumbers the later ones, so every module that calls the server needs rebuilding (a
  partial rebuild left win32u on the old numbers: no desktop, and each program started another explorer.exe until
  WSL ran out, 2026-11-24).

## server, services: real process ids across the pipe bridge and the service forward (R6 step 2 of SESSION0_PROCESS_IDS.md, 2026-11-24)

- `server/session0.c` (`pipe_request`, `session0_open_pipe`, the `PIPE` handler): a `PIPE` request carries the
  opener's process id after the pipe's name (`include/wine/wex_session0.h`, protocol version 7). Session 0 keeps it
  only when it lies in a block it leased to the server at the other end of the link (`id_of_peer`: the block's
  recorded Unix pid, account and start time), else 0 as before. Each lease has a serial (in memory only).
- `server/named_pipe.c` (`pipe_bridge_accept`, `pipe_end_get_connection_attribute`): the bridged pipe's client
  process id is that id, so a server in session 0 reads the opener's real id (`GetNamedPipeClientProcessId`), as on
  Windows. The pipe keeps the lease's serial; once the block has gone to another server
  (`session0_id_lease_current`), the id reads 0, so it never names a later process that got the same id.
- `programs/services/rpc.c` (`svcctl_QueryServiceStatusEx`, `enum_merged`): B85's zeroing of session 0's service
  process ids is removed; an id of session 0's is unique across servers now and is reported as it is.
- Test: `scripts/lab/system-tier-t1.sh` checks that A reads the same process id for a service of session 0 as session
  0 does, in block 0, and that a pipe server in session 0 reads the opener's own id (probe: `svcstate` prints `pid=`,
  `pipeserve` `clientpid=`, `pipesay` `self=`). The descriptor-leak check now sends the build's protocol version and
  counts its 40 session links (it sent version 5 and so made none since step 1).
- Codex review: the four findings (an id kept after its block's lease ended, no start-time check, the layout change
  without a new version, the leak check's old version) are fixed; malformed trailers and lease reuse have no T1 case.

## services: one check for "a service of session 0"; four unused forward wrappers removed (R7 of SESSION0_SPLIT_REVIEW.md, 2026-11-24)

- `programs/services/services.c`, `services.h` (`service_is_session0s`): the test "this session forwards, and the
  service is not its own or not known here" is one function, used by `rpc.c`'s GetServiceDisplayNameW,
  GetServiceKeyNameW and OpenServiceW, and by the start of the auto-start services. CreateServiceW keeps its own test
  (a new service, known by name and type only).
- `programs/services/forward.c`, `forward.h`: the wrappers for QueryServiceConfigEx, QueryServiceStatus,
  ControlServiceExW and EnumDependentServicesW are gone. Nothing called them: Wine's service manager does not
  implement those calls (session 0's neither), and sechost does not use them.
- `dlls/windows.security.authentication.web.core/broker.c` and the token broker (`src/programs/tokenbroker/main.c`):
  the pipe code is `wine/wex_pipe.h`'s, as DWM's already is. The client connects with `wex_pipe_connect`, checks the
  server with `wex_pipe_server_is( pipe, L"tokenbroker.exe" )` plus its own check that the server runs as the same
  user, and sends with `wex_pipe_transact`; the broker creates its instances with `wex_pipe_create` (the user-only
  descriptor as SDDL) and reads and writes with `wex_pipe_io`. The server check now opens the broker with
  `PROCESS_QUERY_LIMITED_INFORMATION`, the Windows rule, which the token-read change allows under enforcement.
  Caller policy (`check_caller`) is unchanged.
- `include/wine/wex_pipe.h`: `wex_pipe_create_instances` (a limit on instances; `wex_pipe_create` is it without one)
  and `wex_pipe_io_until` (also ended by a stop event; `wex_pipe_io` is it without one; an ended I/O reports 0
  bytes). `wexelevate` uses them: its `pipe_io` (bounded, ended by the service's stop) and both pipe servers
  (`\pipe\wexelevate`, and B0's `\pipe\wexelevate.r9` with its 8 instances). Its out buffer is now the request size
  instead of 4096 (replies are small). Its audit sites `pipe-start-io` and `pipe-io-result` are one, `pipe-io`. The
  lab agent's connect to B0 (`standard.c`) keeps its own open: `wex_pipe_connect` would add identification-level
  impersonation and a wait for a busy pipe, which that path was not built for.
- `wex_pipe_connect`: a pipe that goes away while the client waits for a free instance now fails with
  `ERROR_FILE_NOT_FOUND` instead of `ERROR_PIPE_BUSY`, so the WAM client starts a new broker as it did before R7
  (Codex review), and DWM's client reports a disconnected port instead of a timeout.
- Codex review of R7: three findings, fixed. The scripts take the repository's `wex-common.sh` when the installed one
  predates `wex_machine_links`, and stop before any change when neither has it (the list is read before the loop, so
  a failure stops them); `wexdev.sh` uploads the library for the guest setup too; the connect error above.

## server: process and thread ids from blocks leased by session 0 (R6 step 1 of SESSION0_PROCESS_IDS.md, 2026-11-24)

- `server/process.c` (`alloc_ptid`, `free_ptid`, `get_ptid_entry`): the id table is indexed by slot. Without
  session 0 a slot's index is slot + `PTID_OFFSET`, as in stock Wine. With session 0 a slot maps into the blocks
  the server holds (`ptid_add_block`, `ptid_block`): index = block * `WEX_ID_BLOCK_SIZE` + slot % that size. When
  the blocks are full, the server asks session 0 for another (`session0_new_id_block`). The free list holds slots + 1.
- `server/session0.c`: block 0 is session 0's own. A `BLOCK` request (`include/wine/wex_session0.h`, protocol version
  6) gives a linked server a new block or one it held before session 0 restarted. A server gets its first block with
  its session id, and a launcher-started server does not start without one.
  - The table is kept in `session0.blocks`: block, account, session, the server's Unix pid and its start time.
  - A block goes to another server only once its server process has ended (pid and start time; a `/proc` entry that
    cannot be read for another reason counts as alive); there are at most 64 blocks per server. A block is given only
    once the table is on disk.
  - The request does not block on its connect; at start a server tries for up to 15 replies. When no new block can be
    had, a freed id is reused sooner than the usual 256-entry delay. A grant whose reply is lost stays counted for
    its server until that server ends.
  - A server that links again asks for each of its blocks back.
- Test: `scripts/lab/system-tier-t1.sh` checks that the ids of sessions A, B and session 0 are in different blocks,
  that session 0's are in block 0, and that A keeps its blocks across a session 0 restart (probe mode `pids`).

## server: the E1 S14 crash-injection lab switch retired (2026-11-24)

Removed lab define: `WEX_E1S14_CRASH_TEST`. Only the S10/S11/S13/S14 token harness built it, and that harness has
not run since 2026-11-09 (it asserted protocol 979 and fixed request positions). The harness is removed with it:
`scripts/test_e1s10_token.sh`, `scripts/test_hku_load.sh`, `scripts/lib/e1s13-fixture.sh`,
`scripts/e1s10_token_probe.c`, `scripts/e1s13_hku_probe.c`, `scripts/e1s13_hku_checks.h` (last in fb28c5d9).

- `server/wex_profile_storage.c`: `save_checkpoint` (an `_exit(86)` at three steps of the durable save) and its
  three calls are gone; `server/wex_profile_storage.h` loses `test_crash_step`.
- `server/wex_e1lab_registry.h`: the lab opcode `WEX_HKU_TEST_CRASH` (9) always denies with
  `STATUS_NOT_SUPPORTED`, as it did in every lab build without the crash switch, next to the retired
  `WEX_HKU_TEST_TRANSFER` (10). `include/wine/wex_profile.h` keeps the number reserved: never reuse it.

Not removed: `WEX_E1S13_HKU_TEST`. `scripts/lab/r8-lab-build.sh` builds it into the lab server and the four
profile DLLs (ntdll, kernelbase, userenv, shell32), and the lab suite's R9 end-to-end cases run it: the
administrator's profile is provisioned and then reused (`E1R8_PROFILE ... reused=`), and a second elevation joins
the loaded profile's lease (`E1S14 join lease`). The harness's raw S10 request negatives (unknown, tombstone,
stale, replay, `raw-*` and the rest) are not ported: they drove lab request layouts of protocol 979 directly. The
lab suite's R9 cases test the verifier's and broker's denials, but no test sends the server a malformed S10 issue
request, as none has since 2026-11-09.

## server: only session 0 writes the machine hives; merge-on-save and the launcher without session 0 removed (R4c of SESSION0_SPLIT_REVIEW.md, 2026-11-23)

The owner's decision 2 retired the launcher without session 0. This removes code from stock files; what stays is
closer to stock Wine.

- `server/session0.c` (`session0_init`): a launcher-started server (`sysrun_active`) whose configuration names no
  session 0 does not start (`fatal_error`). Plain prefixes, the setup account and development mode are unchanged.
- `server/registry.c`: `save_branch_info` has an explicit storage kind (`HIVE_FILE`, `HIVE_MACHINE_COPY`,
  `HIVE_AGENT`, `HIVE_MANAGED`) and `save_branch` switches on it. A machine hive of the launcher's machine root, or a
  prefix's link into the machine root, is `HIVE_MACHINE_COPY` and is never written by the server that loaded it.
- Removed from `server/registry.c` (about 680 lines): the S3 merge-on-save (the `.reg.lock`, loading the file into a
  temporary tree, replaying tombstones and dirty keys and values by `mod_seq`, `in_merge`), the per-session keys and
  values of a shared hive (`is_per_session_key`, `is_per_session_value`, `has_ephemeral_mods`), the in-place save
  of a machine hive with the raised group (`save_hive_in_place`, `hive_access`, `machine_hive_saved`), and the
  `mod_seq` fields of keys and values. A branch of the server's own (`HIVE_FILE`) is saved as stock Wine saves it,
  plus an `fsync`.
- `include/wine/wex_session0.h`: the per-session key list is ntdll's routing list only.
- Tests: `test_sysrun_server.sh` sets session 0 up before any section, in the lab suite too; `WEX_SKIP_SESSION0` and
  `s0_conf_off` are gone; the lab's R9 block stops and starts session 0 instead of reconfiguring the launcher.

## comctl32: BCM_SETSHIELD; win32u: menu short cut gap; taskmgr: nothing clipped (2026-11-23)

Wine branch `claude/taskmgr-labels-shield`, on `70c5ce49`: `d8a22517` (comctl32), `45716a41` (win32u), `cea7e751`
(taskmgr). A follow-up to the Task Manager section below.

* `dlls/comctl32_v6/button.c`: `BCM_SETSHIELD` (was unhandled).
  * It returns 1 and keeps user32's shared small `IDI_SHIELD` (Wine's own shield art, `OIC_SHIELD`).
  * The shield is drawn as the button's image when no `BM_SETIMAGE` image or image list is set: beside the text and
    centred with it, with a gap of two edges. It is drawn themed and unthemed and is counted in `BCM_GETIDEALSIZE`.
  * A command link shows it in place of its arrow. `BM_GETIMAGE` doesn't return it.
  * This also gives the task dialog's elevation buttons their shield.
  * Test: `dlls/comctl32/tests/button.c` `test_shield`.
* `dlls/win32u/menu.c` (popup menu layout): the space reserved for a tab now goes before the short cut text instead of
  after it, so a short cut no longer touches the widest label (taskmgr's "Lock Computer WinKey+L" at 120 DPI). Item
  widths are unchanged; user32's menu tests pass.
* `programs/taskmgr`: nothing clipped under the stock theme or Open Luna, at 96 and 120 DPI.
  * List columns are at least as wide as their heading in the header's font, including a visual style's content
    margins (`uxtheme` delay-imported).
  * The first two status bar parts are as wide as their text, at least XP's 100 and 110 pixels. They give up their
    spare room when Commit Charge and the size grip would not fit.
  * The all-users check box and button are wider.

## server: the E1 lab code out of the stock files, behind hooks (R5 of SESSION0_SPLIT_REVIEW.md, 2026-11-23)

Wine branch `claude/r5-elevation-engine` (on development c8f1bb13, which has R2, R3 and the token-read change). No change of behaviour in either build: a normal build preprocesses `registry.c`, `token.c` and
`sysrun.c` exactly as before, and `named_pipe.c` up to one pair of braces. The lab code (the switches
`WEX_E1S6_TRANSPORT_TEST`, `WEX_E1S10_TOKEN_TEST`, `WEX_E1S13_HKU_TEST`, `WEX_E1_TEST_HOOKS`, `WEX_E1S14_CRASH_TEST`
(retired 2026-11-24, above) and `WEX_R8_SERVER_TEST`, about 2,600 lines) moved into WineExplorer files; the hooks it left behind:

- `named_pipe.c` (about 990 lab lines before, 20 now). The R8 binding of a server end and its four E1R8 operations
  are `wex_e1lab_pipe.c`, a file of its own. Hooks: the `binding` pointer of `struct pipe_end` and the `desktop` of
  `struct pipe_writer` (as before), `e1lab_pipe_binding_free` where the binding was cleared,
  `e1lab_pipe_e1r8_op` for an E1R8 request in `get_pipe_caller_binding`, `e1lab_pipe_session0_endorse` for R9's
  broker in session 0. `E1S6_BINDING_AUDIT` moved to `wex_e1lab.h`.
- **One E1R8 codec.** `wex_e1lab_pipe.c` decodes the broker's tuple, encodes ENDORSED and decodes the verifier's
  RECEIPT (type 30) with `e1r8_codec.h`, the codec wexelevate and consent use (moved to `src/include`, assembled
  into Wine's `include/`); the hand-written decoder and encoder are gone. The receipt's account name now follows the
  codec's account rule (the S4 grammar) instead of "printable ASCII"; the verifier only ever sends canonical names.
  A malformed receipt keeps its audit labels and their order (`receipt-frame`, the evidence labels, then
  `receipt-name`).
- `registry.c` (about 820 before, 15 now) and `token.c` (about 470 before, 40 now): the lab hives and the S10 token
  context work on the files' own structures (`struct key`, `struct token`) and static helpers, so the code moved
  into `wex_e1lab_registry.h` and `wex_e1lab_token.h`, which hold code and are included once, at the place the
  code was, with the switches only (a separate file would need those structures and helpers exported). Hooks: the
  two includes; `load_e1s_profile` and `create_e1s_account_token` call `e1lab_load_e1s_profile` and
  `e1lab_create_e1s_account_token`; each function of `e1s_token.h` with a lab body calls its `e1lab_*` body; the
  stubs without the switches are unchanged.
- `sysrun.c` (WineExplorer's file; about 320 before, 10 now): the S6 endorsement, the lab generations and the lab's
  broker images are `wex_e1lab_sysrun.c`, a file of its own. Hooks: `e1lab_sysrun_main_image` in
  `sysrun_main_image`, `e1lab_sysrun_e1s6_endorse` in `sysrun_e1s6_endorse`. `SYSRUN_CONF` moved to `sysrun.h`.
- `server/Makefile.in` lists the new files; `scripts/lab/r8-lab-build.sh` rebuilds the two new objects with the
  lab switches.
- `tools/make_requests` also reads `server/wex_e1lab_*.h` for the status names of `request_trace.h` (it read only
  `server/*.c`), so the table stays as it was before the code moved.

## ntdll, server: one table of the registry handles of session 0 and the virtual store (R3 of SESSION0_SPLIT_REVIEW.md, 2026-11-23)

Wine branch `claude/r3-registry-handles` (on `claude/r1-policy-tables` 2a2b2946, with development's WAM head d5e17250
merged for the token broker's header). New WineExplorer file
`dlls/ntdll/unix/wex_regkey.c` (in `dlls/ntdll/Makefile.in`); the stock files keep hooks.

- **One handle table.** The session 0 keys (`regsrv_*`, T1) and the virtual store keys (`regvirt_*`, T2b) were two
  tables, one in `server.c` and one in `registry.c`. They are one table in `wex_regkey.c` (handles
  `0x40000000 + index * 4`), with the channel to session 0, the routing of paths and the virtual store moved there
  unchanged. A key of this process's own server ("local") is not in it. `unix_private.h` has the interface
  (`wexkey_*`, `struct wexkey_target`); `get_unix_tid` in `server.c` is no longer static. The older T1, T4a and T2b
  entries below that name `regsrv_*` and `regvirt_*` describe the code before this move.
- **Hooks in the stock files.** `registry.c`: create and open ask `wexkey_target_init` where a key goes,
  `wexkey_virtualize` after a session 0 answer, and the `wexkey_virtual_*` calls for a virtual key; every other key call
  goes through `wexkey_server_call` (session 0 for a session 0 key, this process's server for any other), which replaces
  the `regsrv_is_handle ? regsrv_call : wine_server_call` pattern there and in `file.c` (`NtQueryObject`) and
  `security.c` (`NtQuerySecurityObject`, `NtSetSecurityObject`). `NtOpenKeyEx` is one function again (the `open_key`
  split of T2b is gone: the virtual store opens a real key through the table). `server.c`: `NtClose` and
  `NtDuplicateObject` give every handle of the table's range to `wexkey_close` and `wexkey_duplicate`.
- **One builder of the user's key path.** `wexkey_user_key_path` ("\Registry\User\S-...") replaces three copies:
  session 0's user prefix, the virtual store's path, and stock `open_hkcu_key` in `registry.c`.
- **Duplication.** A virtual store key can be duplicated (it was refused with `STATUS_NOT_SUPPORTED`): the copy gets
  its own handles of the real and the store key. Both kinds can be duplicated into another process and from another
  process (they were refused). Into another: the source writes a record of the entry (kind, access, absolute path) into
  a section and queues a new system APC, `APC_WEX_REGKEY` (`server/protocol.def`: the `wex_regkey` members of
  `union apc_call` and `union apc_result`; `server/thread.c` `queue_apc`: `PROCESS_DUP_HANDLE` on the target and the
  section duplicated into it, as for `APC_MAP_VIEW`; `server.c` `invoke_system_apc` calls `wexkey_receive`). The
  target accepts only a path that session 0 holds for it, and opens the key with its own token on its own channel at
  the first use, as after a new channel; a virtual key's store key is the target user's own. The record's section must
  be a data section (not an image or file mapping), and only the record's size is mapped. A duplicate with an access of
  its own gets real and store handles of that access. So the target's token
  decides, not the source's grant. From another process: `APC_DUP_HANDLE` to the source, which then sends it. A
  duplicate keeps the source's registry view (`KEY_WOW64_*`), so that a reopen after a lost channel finds the same key
  (before, a duplicate within the process lost it). `include/wine/server_protocol.h` regenerated (protocol 987).
- Not done (comment at the top of `wex_regkey.c`): inheritance into a child process (the child's loader takes entries
  before anything from the parent could arrive, and the startup information has no room for the table), and
  `NtSaveKey`/`NtLoadKey`/`NtUnloadKey` on a session 0 key.
- Tests: `scripts/lab/system-tier-t1.sh` `xdup64_push`, `xdup64_pull`, `xdup32_push`, `xdup32_pull` (a session 0 key
  into and from a child process, the 32-bit one in its own view); `scripts/test_sysrun_server.sh`
  `st_virtual_key_handles_duplicate_within_and_across_processes`; the probe's `xdup` and `xget` modes
  (`scripts/system-tier-probe.c`).

## server, ntdll, services.exe: one table per placement rule (R1 of SESSION0_SPLIT_REVIEW.md, B82, 2026-11-23)

Wine branch `claude/r1-policy-tables` (on `claude/session-services` 6a6c7536, with B85's `claude/b85-service-pids`
merged). No new stock file; the session 0 changes below replace earlier ones of the same files.

- **One list of the keys of each session (R1a, B82).** `server/registry.c`'s merge-on-save list
  (`hklm_ephemeral_prefixes`, `hku_default_ephemeral_prefixes`) now comes from `WEX_SESSION_MACHINE_KEYS` and
  `WEX_SESSION_DEFAULT_USER_KEYS` in `include/wine/wex_session0.h`, the list ntdll routes by. The server's own copy
  lacked `Hardware`, both `ServiceCurrent` keys and both `SafeBoot\Option` keys, so a server that shares a machine hive
  file merged its copy of them into that file. The case-insensitive "prefix up to a backslash" matcher, written three
  times (`match_ascii_prefix_ci`, ntdll's `regsrv_match` and `regvirt_match`), is `wex_session_key_match` in that
  header.
- **A service's own value places it (R1b).** `programs/services`: `WexSessionService` (REG_DWORD) in a service's key, 1 =
  every session runs it itself, 0 = session 0 only; without it the built-in defaults decide as before (drivers and
  `Winedevice*` always the session's, then the named services of `default_session_service`). Read when the service
  manager loads the service (`load_session_service`); a session's manager sees a new value after its restart. Replaces
  6a6c7536's `HKLM\Software\Wine\Services\SessionServices` list, which no default set (B76's lab VM used it for
  `ClickToRunSvc`). `is_session_service` takes the value; `service_is_session_service` (an entry) and
  `is_session_service_name` (session 0's part of an enumeration: this session's entry of that name decides) wrap it.
- **One table of the machine root's trusted images (R1c).** `server/sysrun.c`: `machine_images` with the roles
  `IMAGE_SYSTEM`, `IMAGE_BROKER`, `IMAGE_DIALOG`, `IMAGE_SAFE_SHELL` and one `machine_image_roles()` replace four lists
  and five copies of the device-and-inode loop. No image changes role (the 32-bit `wexelevate.exe` stays a broker image
  only). The lab-only broker lists under `WEX_E1S6_TRANSPORT_TEST` are left for R5.
- Test: `scripts/lab/system-tier-t1.sh`, `session_service_value_*` (a service created from session A with
  `WexSessionService`=1 runs in A, not in session 0, and session B has its own stopped copy).
- **A service that is auto-started in session 0 only (2026-11-25, Local Accounts).** `programs/services`:
  `WexStartInSession0Only` (REG_DWORD) in a service's key, 1 = the auto-start loop (`scmdatabase_autostart_services`) skips it
  unless this service manager is session 0's own (`in_session0`: session 0 with the system role, set in
  `init_forward_mode`); `load_session0_start_only` reads it, `struct service_entry` has `session0_start_only`. A plain prefix
  and a session without session 0 do not run the service by themselves; it can still be started on demand. `loader/wine.inf.in`
  gives the new service `wexaccounts` (`programs/wexaccounts`, the Windows side of Local Users and Groups) the value and its
  entry (`AddService=wexaccounts` in the four install lists, `[WexAccountsService]`, `[WexAccountsServiceKeys]`). Test: section
  `s0_accounts` of `scripts/test_sysrun_server.sh` (runs in session 0, a session does not run its own, a plain prefix leaves it
  stopped and starts it on demand). Since batch 1139 `[WexAccountsServiceKeys]` also sets `ServiceSidType`=1 (unrestricted) for
  `wexaccounts`, so that services.exe puts NT SERVICE\wexaccounts into its token, which the server's check of the accounts pipe
  (B114, `claude/accounts-service-sid`) requires; the service stays an own-process service. Test: `s0_accounts_chain`.
- **F1: service and driver configuration through session 0's service manager, as the caller (2026-11-27, B128).**
  docs/REGISTRY_CHANNEL_SYSTEM_ROLE.md, F1. `server/protocol.def`, `server/session0.c`: a request `get_session0_use`
  (reply: `client`, the server uses session 0; `server`, it is session 0), protocol version 1003. `programs/services/forward.c`
  (`forward_available`): a session forwards when its server uses session 0, as the server says, no longer when session 0's
  `svcctl` pipe answered at the moment services.exe started; a session that started before session 0's service manager
  served every service itself for its whole life, wrote their keys in session 0's machine registry as its system role and
  started session-0-only services locally (B128). `forward_open_manager` fails closed: a call that needs session 0's service
  manager waits up to 15 s for it, then fails with `RPC_S_SERVER_UNAVAILABLE`; `svcctl_OpenSCManagerW` does not wait, and
  `manager_remote` connects at the first call that needs session 0. `programs/services/rpc.c`: a session's own service (a
  driver, a built-in session service) is created, changed (`ChangeServiceConfigW`, `ChangeServiceConfig2W`), secured
  (`SetServiceObjectSecurity`) and deleted in session 0 too, as the caller, with the access of the session's handle
  (`session0_service_open`); the session then takes the configuration and the security descriptor from session 0's key
  (`service_reload_config`), a new one is loaded there (`scmdatabase_load_service`), and `OpenServiceW` and
  `QueryServiceObjectSecurity` of its instance check against session 0's descriptor as it is now.
  `programs/services/services.c`: a forwarding session never writes a service's key (`save_service_config` refuses,
  `scmdatabase_remove_service` leaves the key to session 0); `load_one_service` is the loading of one service, shared by
  `scmdatabase_load_services`. A driver or session service made this way is in session 0's service database at once
  (session 0's manager serves every service); `CreateService` starts nothing, and session 0 starts an auto-start one at the
  next boot as before F1, when the key was in session 0's machine registry too: no instance starts that did not before. `programs/services/Makefile.in` imports ntdll (the server request). Test: section
  `f1_svc_config` of `scripts/test_sysrun_server.sh` (the elevated administrator's create of a service and of a kernel
  driver reaches session 0 and the session sees the driver; a change is written by session 0; a standard user's create is
  refused; deletes go through session 0; a session that started while session 0's service manager was down fails a create
  with 1722 and writes nothing, then forwards). The suite's own system role services (`WexSvcSys`, `WexSvcLs`, `WexSvcNs`)
  are marked `WexSessionService`=1: the sessions ran them only because forwarding had latched off. Before B147, F1's
  "as the caller" ran as session 0 itself (its pipe impersonation returned session 0's own token); since B147 a
  session's system role is checked in session 0 as its account (B132), so a standard user's system role is refused
  `SERVICE_START` and `WRITE_DAC` on session 0's services by the native default descriptor, as on Windows. Section c3
  expects those refusals (`c3_session_system_role_cannot_start_a_session0_service`,
  `c3_standard_users_system_role_cannot_set_a_session0_descriptor`): do not restore the old expectation.

## rpcrt4: the binding of a generic handle was leaked by every call (B109, 2026-11-25)
- `dlls/rpcrt4/ndr_stubless.c` (`ndr_client_call`): `finally_ctx.hbinding` was filled from `hbinding` before the call began, when it
  was still NULL, and the handle that `client_get_handle` made was only put in the local variable. The cleanup
  (`client_free_handle`) therefore passed NULL to the generic handle's unbind routine, so the binding it had made was never freed,
  and with it the association's reference and the connection pooled in that association. Every call with an explicit generic
  binding handle leaked one of each (the async path, `NdrAsyncClientCall`, stores the handle at once and is not affected). The
  fix sets `finally_ctx.hbinding` after `client_get_handle`. Found through the service manager's forwarding in a session
  (`programs/services/forward.c`, one binding with options of its own per call): session 0's `services.exe` kept one thread and
  four descriptors per manager handle until the session ended, up to the bridge's 256 connections per account, after which every
  forwarded call failed with 1722 (the Edge MSI's "Failed to install service ... RPC server unavailable", B108, and the merged
  `EnumServicesStatusEx`, B109). Test: section `s0_scmloop` of `scripts/test_sysrun_server.sh` (600 manager and service handles in a
  user's session with merged enumerations: no failure, and session 0's `services.exe` within 60 threads of where it began; before the
  fix it reached about 270 and the loop failed within 300 rounds).

## DWM broker over a named pipe (2026-11-23)

Wine branch `claude/dwm-pipe`, on `claude/compositor-review` `49215d78`. Owner decision; the design is in
`DWM_ARCHITECTURE.md` section 2.0, agreed with the Session 0 reviewer.

The wineserver DWM channel is removed. That reverts "DWM control channel" (2026-11-02) and the server and capability
parts of "explorer starts and supervises the DWM broker".

Server and system:
- `server/dwm.c` is deleted.
- Removed: the `dwm_*` requests in `protocol.def` and the regenerated protocol files; the desktop fields in
  `server/user.h`; the hooks in `winstation.c` and `process.c`; `ProcessWineDwmChannel` in
  `dlls/ntdll/unix/process.c`, `dlls/wow64/process.c` and `include/winternl.h`; `get_window_desktop`.
- `window_desktop_denied` is static again.

New, project files in the Wine tree:
- `include/wine/wex_pipe.h`, listed in `include/Makefile.in`: the shared pipe transport (instance, connect,
  overlapped transact with timeouts), the server check (image plus ordinary token), and the AppContainer grant a
  broker gives itself.
- `include/wine/dwm_protocol.h`: the 16-byte request and reply headers, the pipe name and descriptor, and one helper
  for the per-desktop object names.

Changed:
- `dlls/dwmapi/dwm_client.c` connects lazily to the pipe of the window's desktop, checks the server, and re-sends its
  state when the broker's generation changes.
- `programs/explorer/dwmhost.c` starts dwm.exe without a capability.
- `dlls/dwmapi/tests/dwm_channel.c` tests the pipe against the real broker: echo sizes, concurrency, the server
  check and an impostor, foreign and other-desktop windows, malformed requests, thumbnails dropped with their
  connection, a Low-integrity client, and handle leaks.

## dwmapi, dcomp, dxgi, explorer: compositor review fixes and dead target path (2026-11-23)

Wine branch `claude/compositor-review` after `df606ddd` (`docs/COMPOSITOR_REVIEW.md` bugs 5-7, 11, 13 and the dcomp/DXGI
dead code):

- `218bea9a` `dlls/dwmapi`:
  - A process's own windows are answered from its attribute table, so caption painting makes no broker calls.
  - Without `DwmService` the broker is never asked.
  - The first call that reaches a new broker (a new desktop epoch) re-sends the process's attributes and
    thumbnails.
  - `DwmSetWindowAttribute` writes the table before its side effects, and a call that fails sends nothing.
  - The materials gate honours high contrast and `EnableTransparency=0`, as the shell bridge does.
  - New `dwm_attr` case: a killed broker gets the attributes back.
- `e7bcaab0` `programs/explorer/dwmhost.c`: when the dwm.exe supervisor does not stop in time, it keeps its handles
  instead of closing them under the still-running thread.
- `49215d78` dcomp and dxgi:
  - `dcomp_surface_resize` holds the device lock throughout.
  - The window-message target path is removed: `IWineDCompSwapChain::set_target`, `WM_WINE_DCOMP_SET_TARGET` and
    the other unused messages, the placement fields and helpers in dxgi, `struct wine_dcomp_layer_params`, and the
    write-only desktop-window property. Present passes no rectangles.

Tests on both architectures:
- dcomp: 1119 tests, 0 failures.
- dwmapi, plain prefix: 0 failures. The tests that need a broker skip.
- dwmapi on a shell desktop with a broker: `dwm_attr` 19 tests, `dwm_thumb` 19 tests, 0 failures.
- dxgi: 35 failures, all display-mode or fullscreen checks that Xvfb's single mode cannot satisfy. These were not
  compared against an unchanged build.

## dcomp: auxiliary producers revoked from the target list (compositor review, 2026-11-23)

Wine branch `claude/compositor-review`, `df606ddd` (on the 11.22 WAM head `97ee37a3`), `dlls/dcomp/device.c`
`dcomp_device_internal_commit`: a successful commit revokes every target's auxiliary producer that is not among the
commit's bindings, instead of collecting the targets in a stack array of `WINE_DCOMP_MAX_CONTENTS` entries. Targets
without a scene were not counted against that limit and a failed commit keeps the auxiliary producers it made, so more
than 32 such targets overflowed the array. Same set of producers revoked as before; dcomp tests 1119/0 failures on both
architectures. The rest of the review (`docs/COMPOSITOR_REVIEW.md`) is not applied yet.

## server: the limited query right opens a token for reading (2026-11-23)

`server/token.c` (`open_token`). With the system role active and elevation enforced, opening another process's or
thread's token needed `PROCESS_QUERY_INFORMATION` (`THREAD_QUERY_INFORMATION`) for any access. On Windows
`PROCESS_QUERY_LIMITED_INFORMATION` is enough (measured on the Windows 11 host: a Low integrity program opens a Medium
one's token for `TOKEN_QUERY`), so Low integrity clients could not check a pipe server's token (the token broker's
client, B86; the planned DWM pipe, `DWM_ARCHITECTURE.md` 2.0).

- Now the limited right is enough when the asked access, after generic mapping, is only `TOKEN_QUERY`,
  `TOKEN_QUERY_SOURCE` and `READ_CONTROL`. `MAXIMUM_ALLOWED`, `GENERIC_READ` (it includes `TOKEN_DUPLICATE`) and any
  right that duplicates, impersonates, assigns or adjusts still need the full query right.
- Why not the full Windows rule: on Windows the token's own descriptor keeps users from copying a SYSTEM token. Here
  the tokens of the system role (`token_create_service`) have no DACL, and users have the limited query on those
  processes (`sysrun.c`, `protect_object`, for task managers), so the full query right on the process is what stops
  a user duplicating a SYSTEM token. Giving those tokens a Windows-like descriptor would allow the plain Windows rule
  (`SESSION0_SPLIT_REVIEW.md`, R7).
- Known divergence: a user can read (`TOKEN_QUERY`) a SYSTEM-role token, which Windows' descriptor refuses.
- Tests (`scripts/sysrun_roles_probe.c`, run by `test_sysrun_server.sh` section c3 for both architectures):
  `low-token` (a Low integrity copy reads its Medium parent's token and cannot open it for duplicate, impersonate,
  assign or `MAXIMUM_ALLOWED`), and `proc-denied` now also checks that the limited query opens no copying, using or
  adjusting right on the tokens of services.exe, winedevice.exe and a service process.

## server, ntdll, launcher: one library under the session 0 links (R2 of SESSION0_SPLIT_REVIEW.md, 2026-11-23)

No change of the link protocol (version 5), and none of behaviour but one tightening: a user's server now ignores
a hive message from session 0 that was cut or came with more than one descriptor (before, it wrote the last
descriptor it got). The copies became one (Codex review: no other difference).

- `server/sysrun.c` (`sysrun_process_is_tcb_system`): the system role's authority, a process started over the
  system role connection with SYSTEM's primary token and SeTcbPrivilege. It replaces the hand-written test in
  `create_service_token`, the E1 broker test and `create_linked_token` (`token.c`) and the pipe binding
  (`named_pipe.c`). The lab endorsement in `sysrun.c` keeps its own test, one audit label per condition.
- `include/wine/wex_sysrun_peer.h` (new): is a socket's peer a process that the setgid launcher started? One
  `/proc/<pid>/status` test with a rule per caller, used by session 0's listener (`session0.c`, another user's
  `wineserver`), ntdll's check of a launcher-started server (`dlls/ntdll/unix/sysrun.c`) and the launcher
  (`tools/wex-sysrun`). The pid is pinned through `SO_PEERPIDFD` in all three; before, only session 0 pinned it.
- `server/session0.c`: `link_send`, `link_receive` and `link_request` replace four hand-built `sendmsg` calls and
  two receive loops. A link has an explicit kind (request, session, hive).
- `include/wine/wex_session0.h`: the request header's last word is a union named by message type (`machine`,
  `saved`, `name_size`, `session_id`); the same word on the wire.

## taskmgr: Windows XP's Task Manager; ntdll and server: process I/O counters and memory figures (2026-11-23)

Wine branch `claude/taskmgr-xp-parity`, `66d8330d` (ntdll, server), `b1ae33c1` and `c002806a` (taskmgr), on `d5e17250`.

* `server/protocol.def`, `server/process.c`: new request `get_process_io_counters`, read from `/proc/<pid>/io`
  (`rchar`, `wchar`, `syscr`, `syscw`). Request numbers shift: rebuild everything after taking it.
* `dlls/ntdll/unix/process.c`: `ProcessIoCounters` uses it (it returned zeros).
* `dlls/ntdll/unix/system.c`: `SystemPerformanceInformation` paged pool from `SReclaimable`, non-paged pool from
  `SUnreclaim` + `KernelStack` + `PageTables`, a peak commit charge; `SystemFileCacheInformation` current and peak size
  from `Cached`. Test: `dlls/ntdll/tests/info.c` `test_query_process_io`.
* `programs/taskmgr`: XP's caption, defaults, strings and layout. Additions:
  * User Name column.
  * Processes from other sessions only with "Show processes from all users". With an Elevation helper and a token
    that is not elevated (`TokenIsElevated`: an administrator's filtered token or a standard user), this is Vista's
    shield button, which restarts Task Manager elevated with `/showall`, so other users' processes are listed only when
    elevated. `get_process_io_counters` needs `PROCESS_QUERY_LIMITED_INFORMATION`, as the VM counters do. The shield
    picture comes from comctl32's `BCM_SETSHIELD` (see "comctl32: BCM_SETSHIELD" above).
  * Column sorting and the selection kept across refreshes. End Process Tree ends the children.
  * Shut Down menu through `wexhost` `WexPowerCan`/`WexPowerDo`, falling back to `ExitWindowsEx` (items the host can't
    do are greyed).
  * Networking page (`GetIfTable2`, graphs, the 26 columns, history options).
  * Users page: one console session; Disconnect and Send Message are greyed.
  * Vista's "Access is denied" message.
  * New files: `netpage.c`, `shutdown.c`, `userpage.c`. `iphlpapi` imported.
* Not done:
  * `GetGuiResources` is still a stub, so the USER Objects and GDI Objects columns are greyed.
  * Skipped on purpose: the UAC Virtualization column, a Services tab, and Open File Location / Properties.

## ntdll: AVL generic tables and RtlIsNameInExpression (B49, 2026-11-19)

General ntdll gaps found by Office 2024's App-V subsystem (`AppVIsvSubsystems32.dll`), whose initialisation failed with
`loader_init ... failed to initialize` while it imported the functions below. Code in `dlls/ntdll/rtl.c`, exports in
`ntdll.spec`, prototypes in `include/ddk/ntddk.h` and `include/winternl.h`, tests in `dlls/ntdll/tests/rtl.c`.

- `RtlInitializeGenericTableAvl`, `RtlInsertElementGenericTableAvl`, `RtlLookupElementGenericTableAvl`,
  `RtlEnumerateGenericTableWithoutSplayingAvl` and `RtlNumberGenericTableElementsAvl` were stubs that did nothing, and
  `RtlDeleteElementGenericTableAvl`, `RtlEnumerateGenericTableAvl`, `RtlGetElementGenericTableAvl` and
  `RtlIsGenericTableEmptyAvl` were missing. They now work on the `RTL_AVL_TABLE` layout of Windows (entries are an
  `RTL_BALANCED_LINKS` header followed by the data; `BalancedRoot` is the parent of the root). The tree is ordered by the
  compare routine and is not rebalanced. `RtlInsertElementGenericTableAvl` now returns the element and takes a
  `BOOLEAN *`, as on Windows (the stub returned nothing and took a `BOOL *`).
- `RtlIsNameInExpression` (new): wildcard matching with `*`, `?` and the DOS characters (`<`, `>`, `"`), case folding
  when `ignore_case` is set (the expression must already be upper case, as on Windows).
- Known limits, not blocking: the AVL tree is never rebalanced (sorted inserts make it a list, only slower); the `*` of
  `RtlIsNameInExpression` backtracks recursively (O(n^k) for many stars, Windows uses a linear state machine);
  `upcase_table` is ignored (`RtlUpcaseUnicodeChar` is used); the DOS wildcard test cases follow the documented
  FsRtlIsNameInExpression rules and were not checked on Windows. `FsRtlIsNameInExpression` in ntoskrnl.exe is still a
  stub that could call this function.

## server: inherited CREATOR OWNER / CREATOR GROUP ACEs of keys (B46, 2026-11-18)

Wine branch `claude/inherit-creator`, a fix to B42's key inheritance (`server/registry.c` `key_inherit_sd`,
`inherit_ace`): the effective ACE a new key inherits from a container-inheritable CREATOR OWNER (S-1-3-0) or CREATOR
GROUP (S-1-3-1) ACE gets the key's owner or primary group in place of the creator SID, with an inherit-only copy that
keeps the creator SID for the keys below (generic rights mapped in the effective ACE), as on Windows. B42 copied the
SID unchanged, which no token holds, so WebView2's setup was denied a key it had just created.
`dlls/advapi32/tests/registry.c`: the CREATOR OWNER case in `test_reg_create_key_security`.

## windows.security.authentication.web.core: token results, accounts and calls off the caller's thread (WAM plan steps 2-4, 2026-11-22)

Wine branch `claude/wam-provider`, `8448c9bb` (docs/WAM_BROKER_PLAN.md, "Status"). Still off by default (`Broker` = 1 turns it on).

* `include/wine/tokenbroker.h`: protocol version 2. Requests also carry the named account's id and the request's
  `Properties` (as NUL-separated pairs); replies carry the token, the account's id and user name, the response
  properties and, for the new kinds `FIND_ACCOUNTS`, `FIND_ACCOUNT` and `SIGN_OUT`, the accounts. Messages up to
  256 KiB.
* `include/windows.security.credentials.idl`: `IWebAccount2` (`Id`, `Properties`, `GetPictureAsync`, `SignOutAsync`,
  `SignOutWithClientIdAsync`; interface ID and method order checked against the Windows SDK 10.0.26100 header, nothing
  copied), and `WebAccount` lists it.
* `dlls/windows.security.authentication.web.core/account.c` (new): `WebAccount` objects (`IWebAccount`, `IWebAccount2`
  `Id`; `Properties`, the picture and sign-out are stubs).
* `broker.c`: the client of protocol 2: token results with a `WebTokenResponse` (token, `WebAccount`, properties),
  `FindAllAccountsAsync`/`FindAllAccountsWithClientIdAsync` and `FindAccountAsync` through the broker. The pipe is
  opened with `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION`; reply buffers that held a token are zeroed before
  they are freed.
* `manager.c`: with the broker on, token requests and account lookups run on a thread-pool thread and complete their
  operation when the broker answers (an interactive request lasts as long as the sign-in); a provider lookup returns a
  provider object for the id and authority; `...WithWebAccount...` requests pass the account. Without the broker
  everything answers at once as before. `async.c`: `async_operation_inspectable_create` is no longer static.
* `response.c`: the vector views hold items (`vector_view_*_create`), `webtokenresponse_create`. `map.c`:
  `map_hstring_pairs`. `provider.c`: `provider_create` (the diagnostic provider uses it).
* `tests/web_core.c`: `test_broker` and `test_broker_sandboxed` (children with a restricted and a low integrity
  token), run only when `WEBCORE_TEST_AUTHORITY` names the local test authority (WineExplorer
  `tests/wam/run-broker-tests.sh`; skipped otherwise; `WEBCORE_TEST_WINDOW` for `tests/wam/run-window-test.sh`).

## windows.security.authentication.web.core: the token broker's client (WAM step 3, plan step 1, 2026-11-18)

Wine branch `claude/wam-broker` (docs/WAM_BROKER_PLAN.md). Off by default: nothing changes without
`HKCU\Software\Wine\WebAuthentication` `Broker` (REG_DWORD 1).

* `include/wine/tokenbroker.h` (new): the broker's pipe protocol (one request and one reply message per exchange,
  versioned, with a request id; the fields as counted UTF-16).
* `dlls/windows.security.authentication.web.core/broker.c` (new), `manager.c`, `private.h`, `Makefile.in`: with the
  switch on, every token request goes to the user's broker (`\pipe\WineTokenBroker\<SID>`, `tokenbroker.exe`
  started on demand); the pipe's server must be a process of the same user; an unreachable broker or an invalid reply
  answers as before (no provider, or the diagnostic provider). `request_token` takes the calling window (the
  `ForWindow` interop calls), which the broker gets for the sign-in window of a later step.
* The broker itself is WineExplorer's (`src/programs/tokenbroker`, GPL); in step 1 it answers as the diagnostic
  provider does.

## msxml3: schema cache documents in another encoding, \uXXXX in patterns (B47, 2026-11-18)

General msxml3 gaps, not tied to this shell; both are in `dlls/msxml3/schema.c` and have tests in
`dlls/msxml3/tests/schema.c` (todo_wine first, removed with the fix). Found by Office 2024's Click-to-Run, whose
App-V API (`OISVAPI::ConfigurePackage`) loads a deployment configuration schema through
`ISchemaCache::add(IXMLDOMDocument)`.

- `create_xmldoc_for_text` (the re-parse of `IXMLDOMNode::xml` in `schema_cache_add`): the text has been converted to
  UTF-8, but a document loaded from an `encoding="utf-16"` source keeps that declaration, so `xmlParseMemory` failed
  and `add` returned `E_INVALIDARG`. It now uses `xmlReadMemory(..., "UTF-8", 0)`.
- `fix_pattern_u_escapes` (new, called from `cache_entry_from_xsd_doc` before `xmlSchemaParse`): MSXML accepts
  `\uXXXX` in an `xs:pattern` value, libxml2's regular expression compiler does not ("not a valid regular
  expression", schema not added). The escapes are replaced by the characters; only a backslash that is not itself
  escaped starts one (`\\u0041` stays a literal backslash and `u0041`); U+0000 becomes U+0001 (XML cannot contain it).

## start.exe: fall back to ShellExecuteEx on ERROR_ELEVATION_REQUIRED (B38, 2026-11-18)

Wine branch `claude/b38-start-elevation`.

- `programs/start/start.c`: when launching a binary via `CreateProcessW` fails with `ERROR_ELEVATION_REQUIRED` (740),
  fall back to `ShellExecuteExW` instead of terminating with `fatal_string_error`. When elevation is enforced,
  `ShellExecuteExW` routes the request to the elevation broker (`wexelevate`) and, when `SEE_MASK_NOCLOSEPROCESS`
  is present (such as with `start /wait`), receives the elevated process handle so that `start.exe` waits for
  the elevated process and propagates its exit code, matching native Windows behavior.

## System tier: session 0 holds the machine registry (T1, 2026-11-11)

Inactive unless configured: a server is session 0 only with `--session0`, and a user's server uses session 0 only
when `/etc/wineexplorer/sysrun.conf` has `session0_socket=` (or, for a server the launcher did not start,
`WEX_SESSION0_SOCKET` is set). Design and tests: `docs/SYSTEM_TIER_DESIGN.md`, `docs/SYSTEM_TIER_WORK_ORDERS.md`.

- `include/wine/wex_session0.h` (new, listed in `include/Makefile.in`): the link message between a user's server
  and session 0, and the per-session keys that stay in each session's server.
- `server/session0.c` and `session0.h` (new, in `server/Makefile.in`): `--session0` listener, trust check of the
  connecting server, registry-only clients, the request `get_registry_channel` and the list of requests a
  registry-only client may make.
- `server/protocol.def`: request `get_registry_channel`; the generated `include/wine/server_protocol.h`,
  `server/request_handlers.h` and `server/request_trace.h`.
- `server/token.c`, `security.h`: `token_describe` and `token_create_described` (a token sent to session 0).
- `server/process.c`, `process.h`: `create_process` flag for a registry-only client, which gets the described
  token; field `wex_registry_client`.
- `server/thread.c`: `init_first_thread` of a registry-only client keeps no Unix pid, affinity or debug level.
- `server/request.c`: a registry-only client's requests outside the allowed list fail with access denied.
- `server/main.c`: option `--session0`; `session0_init` after the master socket.
- `server/registry.c`: a server whose programs use session 0 never saves the machine and `.Default` hives.
- `server/registry.c` (Group Policy, [GROUP_POLICY.md](GROUP_POLICY.md)): in a user's hive held by session 0 the
  keys of the two policy trees have a descriptor by path (the user reads; SYSTEM and Administrators write); the
  trees are emptied and their roots created when the hive is loaded; `rename_key` refuses the keys above a tree to
  a caller who may not write the tree. `loader/wine.inf.in`: the service `gpsvc` (`wexpolicy.exe`, automatic).
- `dlls/advapi32/security.c` (`LookupAccountSidW`): the SID of the process token's user resolves to
  `WINEUSERNAME` on this computer. With session 0 each account has a mapped SID that the stock table (RID 1000
  of the fixed computer SID) does not know; `GetUserName` failed, `USERNAME` was empty and every profile was
  `C:\users`. Other accounts' mapped SIDs are not resolved yet.
- `server/registry.c`: a "Volatile Environment" key found in a user's hive file is dropped when the hive is loaded
  (at server start and by session 0). Once in a file, for example a copy of a template prefix, it was an
  ordinary key and stayed for ever with the template account's name and paths.
- `loader/wine.inf.in` (`[CurrentVersion]`): the current user gets Windows' defaults for
  `Themes\Personalize` (`AppsUseLightTheme` 1, `SystemUsesLightTheme` 1, `EnableTransparency` 1,
  `ColorPrevalence` 0) and `Control Panel\Accessibility\HighContrast` (`Flags` "126", empty scheme), without
  overwriting existing values. Uno and WinUI programs read them and fell back to their own defaults. A missing
  `TextScaleFactor` is Windows' own default (100 %) and stays missing. Also `dlls/dcomp/device.c` and some server
  files were consolidated without a change of behaviour ([WINE_REUSE_REVIEW.md](WINE_REUSE_REVIEW.md)).
- `dlls/msi/package.c` (`MSI_OpenPackageW`): when the package cannot be copied to `%WINDIR%\Installer` (a
  per-machine package without the right to write the machine root), a line goes to the `/l` log and, unless the UI
  level is none, Windows' "could not be opened" message is shown; before, the install failed with 1627 and an empty
  log ([KNOWN_BUGS.md](KNOWN_BUGS.md) B4, part 1). The return code is unchanged.
- `dlls/shell32/control.c` (`Control_DoLaunch`): when more than one argument follows the applet token, the rest of
  the command line goes to the applet whole as the `CPL_STARTWPARMS` parameters and the applet is chosen by that
  token (`@n` or a name), as on Windows and in ReactOS's `control.c`; before, only the last argument arrived. The
  one-argument forms (`foo.cpl,@1`, `foo.cpl,,3`, `foo.cpl Name`) parse as before. `loader/wine.inf.in`: `.theme`
  files open Display Properties' Themes tab with the theme selected (`themefile`, XP's command); `desk.cpl` reads
  `@<tab>`, `/Action:OpenTheme` and `/file:` ([KNOWN_BUGS.md](KNOWN_BUGS.md) B6).
- `include/shobjidl.idl`, `dlls/shell32` (`shfldr_desktop.c`, `shellole.c`, `shell32_classes.idl`): the
  `VirtualDesktopManager` class (`{aa509086-...}`, Windows has it in `twinapi.dll`) with `IVirtualDesktopManager`
  for one desktop (every window on it). Edge asks for it at start (bug B10); Wine had neither the interface nor the
  class. Test in `dlls/shell32/tests/shellole.c`.
- `dlls/apphelp/apphelp.c` (`SdbGetPermLayerKeys`, `SdbSetPermLayerKeys`) and `dlls/ntdll/version.c`
  (`version_init`): Windows' per-program compatibility layers (`AppCompatFlags\Layers`) are read and written, and a
  program with an OS layer (`WINXPSP3`, ...) sees that Windows version when `AppDefaults` names none (B5).
- `dlls/shcore/main.c` (`IsOS`), `Makefile.in` (delay import of netapi32): `OS_DOMAINMEMBER` answers from
  `NetGetJoinInformation` (a domain join) instead of always TRUE. Chromium reads it as "the device is managed":
  Edge then skipped its modal first-run dialog (B10). Test in `dlls/shcore/tests/shcore.c`.
- `server/fd.c`, `server/sysrun.c`, `server/sysrun.h` (Wine 273d23bb): the name lookups around a system group
  client's file operations use the raised group too (`sysrun_stat`, `sysrun_lstat`, `sysrun_realpath`: a new fd's
  `realpath`, the `lstat` of a link, a rename target's existence check, the check before a delete-on-close
  unlink). In a directory only the system group can search, a file had no name, so a rename failed, a
  non-replacing rename could replace, and DeleteFile did not delete (B28). Suite case
  `c4_elevated_process_renames_in_a_group_only_directory` in `scripts/test_sysrun_server.sh`.
- `server/registry.c` (`notify_hive_mount`, Wine c2913ae2 and the follow-up for unloads): loading a hive
  (NtLoadKey, session 0's user hive) tells the parent's REG_NOTIFY_CHANGE_NAME watchers, as on Windows; only a key
  created by a program did. gpsvc (`wexpolicy`) waits on HKEY_USERS for a user's hive and saw a logon only through
  its two-second timer. An unload tells nobody on Windows 11 (measured, elevated); stock Wine's RegUnLoadKey still
  does (it deletes the key), marked todo. Test in `dlls/advapi32/tests/registry.c` (`test_reg_load_key`).
- `dlls/user32/sysparams.c` (`CalculatePopupWindowPosition`, new; `user32.spec`, `include/winuser.h`:
  `TPM_WORKAREA` and the prototype; Wine 4cfc7a2f): it was a stub. Aligned at the anchor, kept clear of the exclude
  rectangle on the TPM_VERTICAL/TPM_HORIZONTAL axis when the anchor is in it (the other side, else the plain
  alignment), then moved into the anchor's work area (anchor inside, or TPM_WORKAREA) or else its monitor; never
  flipped without an exclude rectangle; invalid flags ERROR_INVALID_FLAGS. Measured on Windows 11. Copilot's
  sign-in (OneAuth) delay-loads it (B27). Test `test_CalculatePopupWindowPosition` in `dlls/user32/tests/monitor.c`.
- `server/fd.c` (`open_fd`, Wine cfa5d889, from the Office branch's 53e70173): CREATE_ALWAYS on a link to a file the
  process may not write replaces the link with a new file in its directory (unlink needs write access to the
  directory, which the kernel checks), as an existing file is overwritten on Windows; a read-only open still
  follows the link. A setup could not overwrite a font that the machine root links into a prefix (B20). Test in
  `scripts/lab/system-tier-t1.sh` (`b20_*`, as a non-root user).
- `server/session0.c` (`request_session_id`, Wine ccf20bec): a new server waits up to 30 s for session 0 to give
  its session id (it was 2 s); linking again after a restart of session 0 still waits 2 s, since it runs in the
  server's own loop. Session 0 is one thread, and a policy refresh writing a user's hive at the same moment could
  make a domain user's first logon fail (B26).
- `server/session0.c` (`notify_service_ready`, `watch_session0_directory`): session 0 tells systemd when its socket
  listens (the sd_notify datagram READY=1 to `$NOTIFY_SOCKET`, without libsystemd; `wex-session0.service` is
  `Type=notify`, and `wex-session0-services.service` no longer polls for the socket). A user's server whose link to
  session 0 dropped watches the socket's directory with inotify and links a second after the socket is made again,
  instead of at its next backed-off try (up to a minute without the machine registry). Polling review.
- `dlls/msi/msi.c` (`MsiIsProductElevated`, Wine 45604a7f): per-machine and managed products are elevated, a
  per-user unmanaged one is not, an unknown product gives ERROR_UNKNOWN_PRODUCT; it always answered TRUE. Test
  `test_MsiIsProductElevated` in `dlls/msi/tests/msi.c` (checked against Windows 11 by a probe).
- `dlls/windows.security.authentication.web.core/provider.c` (new), `manager.c`, `map.c`, `private.h`, `Makefile.in`
  (Wine 8b534d09; 04d50dcb converts the module's files to LF): a diagnostic account provider, off by default. With
  `HKCU\Software\Wine\WebAuthentication` `DiagnosticProvider` = 1, provider lookups answer with a provider for the
  id and authority asked for and token requests are written to the log and fail (silent ones with
  UserInteractionRequired, interactive ones with ProviderError), to learn what a program asks a broker for
  (WAM_PLAN step 3, Copilot's sign-in). Wine-only test `test_diagnostic_provider`. Wine fcdb13f42d4 (2026-11-24):
  a silent `consumers` request fails with `0x80070525` (HRESULT_FROM_WIN32(ERROR_NO_SUCH_USER)), as Windows 11
  26300 answers a silent request that names no account; it was `0x80860006`.
- `dlls/dwrite/opentype.c` (`opentype_get_named_instance_count`, `opentype_get_named_instance`: fvar instance
  records and a STAT reader), `font.c` (font set entries, `init_font_data`, `IDWriteFont::Equals`), `main.c`,
  `dwrite_private.h`: a variable font with a STAT table gives a font set one entry per fvar named instance, as on
  Windows. Each instance takes its weight, stretch and style from its coordinates; in the weight/stretch/style
  model its non-WWS axes (opsz, ...) name a family of their own ("Segoe Sans Text"), with the STAT names of the
  WWS axes as the face, and in the typographic model its subfamily name is the face. Names follow STAT: the axis
  value matching each coordinate, non-elidable names in axis order, the elided fallback name when none is left.
  Microsoft Copilot looks up "Segoe Sans Text" in such a collection (B15). Test `test_fontset_named_instances` in
  `dlls/dwrite/tests/font.c` with the generated font `wine_test_var.ttf` (`wine_test_var.py`); passes on Windows
  11 and Wine. Step 2 (Wine 073694ae, `font.c`, `main.c`, `opentype.c`): a named instance's face is drawn at its
  axis values (FreeType's named-instance face index); a font set entry's face reference carries the instance's
  axis values, a reference whose values are a named instance makes that face (`factory_create_fontface`), and the
  face cache and `IDWriteFontFace5::Equals` tell instances apart. Other axis values still give the default
  instance (FIXME). Test `test_fontface_named_instances` (a gvar glyph in the test font; passes on Windows 11 x64
  and x86 and on Wine).
- `dlls/dwrite/font.c` (`fontcollection_add_replacements`): the system collection also takes family mappings from
  `HKLM\Software\Wine\Fonts\Replacements`, after the user's `HKCU` ones (a name already mapped or installed stays).
  The image writes its font aliases there as well as in `FontSubstitutes`, which only GDI reads; DirectWrite
  programs (Edge, Chromium, Copilot) asked for "Segoe UI" and found nothing (B16). Windows' DirectWrite does not
  read `FontSubstitutes`, so it is left alone. Wine-only test in `dlls/dwrite/tests/font.c`
  (`test_system_fontcollection_replacements`; the tests now import advapi32).
- `dlls/sppc/sppc.c`, `sppc.spec`, `dlls/slc/slc.spec` (forwarded), `include/slpublic.h`, `include/slerror.h`
  (Wine 0a4d72b3): `SLRegisterEvent` and `SLUnregisterEvent`, which were stubs. A registration of one of the three
  documented event IDs (case-sensitive) is remembered, can be removed once, and is never signalled, since nothing
  fires licensing events on Wine; argument checks and error codes are Windows 11's (`SL_E_INVALID_EVENT_ID`,
  `SL_E_EVENT_NOT_REGISTERED`, `E_HANDLE`). Copilot called it after "Continue with Microsoft" and died (B25). Test
  `test_SLRegisterEvent` in `dlls/slc/tests/slc.c` (passes on Windows 11 x64 and on Wine x64 and x86; 32-bit slc on
  Windows refuses a registration through an `SLOpen` handle, which the test marks broken).
- `dlls/msi/action.c` (`publish_product_properties`): `Assignment` is 1 for a per-machine install, as on
  Windows (it was always 0). Office 2016's setup reads `AssignmentType` and asked for the source list of a
  per-machine product in the per-user context, which gave 1605 and stopped its uninstall (B18). Wine's own test
  (`dlls/msi/tests/action.c`) expected 1 already (a todo).
- `server/named_pipe.c` (`pipe_bridge_lookup`, `pipe_bridge_allowed`, `is_lrpc_pipe_name`): a user's server that
  has no pipe `lrpc\NAME` (an ncalrpc endpoint of rpcrt4) opens session 0's through the T5.2 bridge, as the
  caller; session 0 checks the pipe's descriptor as for `svcctl`. Not bridged: every session's own rpcss endpoints
  (`epmapper`, `irpcss`, `irot`), Wine's lsass (`lsasspirpc`: it reads and writes its callers' memory by process
  id, so it serves its own server only; bridged, `secur32`'s DllMain waited for ever), and names made from a process
  id or OXID (`LRPC<pid>.<n>`, `\pipe\OLE_<oxid>`), since process ids are per server. A bridged connection reports
  client process id 0 to session 0's services (the opener has no process there). A service in session 0 can so offer its RPC interface to users' programs, as
  on Windows (B17, Office's licensing service). Test in `scripts/lab/system-tier-t1.sh` (`lrpc_*`).
- `dlls/win32u/defwnd.c` (`sys_command`, `SC_MAXIMIZE`): an already maximized window is left alone, as on Windows;
  a hidden window created with `WS_MAXIMIZE` was shown and activated, and Edge's activation handler then ran on a
  half-built browser and crashed (B10). Test `test_SC_MAXIMIZE_maximized` in `dlls/user32/tests/win.c`.
- `dlls/ntdll/loader.c` (`LdrResolveDelayLoadedAPI`): when a delay-loaded DLL or function is missing, the module's
  failure hook gets the import's name (it got the low word of the name's RVA), the Win32 error, and the system
  routine runs when that hook returns NULL, as on Windows (B14). Test in `dlls/ntdll/tests/rtl.c`, and in
  `dlls/kernel32/tests/loader.c` (by the UWP session). `dlls/kernelbase/loader.c` (`DelayLoadFailureHook`): raises
  `ERROR_DELAY_LOAD_FAILED` (0x505) with the same two parameters, as Windows does (checked there with an MSVC probe
  by the UWP session), instead of Wine's stub exception; .NET Native's delay-load filters catch 0x505 and take
  their built-in fallback, so `mrt100.dll` is not needed.
- `dlls/kernelbase/locale.c`, `kernelbase.spec`, `kernel32.spec`: `SystemTimeToTzSpecificLocalTimeEx` and
  `TzSpecificLocalTimeToSystemTimeEx` (stubs before): the dynamic zone's rules for the time's year, then the
  existing conversion (B13). Test in `dlls/kernel32/tests/time.c`.
- `dlls/windows.security.authentication.web.core` (new), `include/windows.security.authentication.web.core.idl`,
  `include/webauthenticationcoremanagerinterop.idl` (new), `include/windows.security.credentials.idl`
  (`WebAccount`, `WebAccountProvider`): Web Account Manager step 1 ([WAM_PLAN.md](WAM_PLAN.md)).
  `WebAuthenticationCoreManager` with its statics, statics 4 and the window interop; `WebTokenRequest` (with its
  properties map), `WebTokenRequestResult`, `WebTokenResponse`, `WebProviderError`. No account provider exists yet:
  token requests complete with `AccountProviderNotAvailable`, provider and account lookups with none, so MSAL-based
  programs fall back to the browser sign-in. `async.c` is Wine's `windows.media.speech` one. Test in `tests/`.
- `dlls/userenv/gpolicy.c` (new, ported from ReactOS, GPL-2.0-or-later, so `userenv.dll` is GPL here and this
  file cannot go to Wine as it is): `RegisterGPNotification`, `UnregisterGPNotification`, `RefreshPolicy`,
  `RefreshPolicyEx`, the critical policy sections, the two foreground waits, and a `DllMain`. Added to the port:
  the notification thread watches the policy writer's serial numbers in the registry. The four stubs left
  `userenv_main.c`; `userenv.spec` and `include/userenv.h` have the new exports. `loader/wine.inf.in` creates
  `HKLM\...\CurrentVersion\Group Policy`.
- `dlls/userenv/userenv_main.c` (Group Policy step 6): `GetAppliedGPOListW` (was a FIXME returning access denied),
  new `GetAppliedGPOListA`, `FreeGPOListA/W`. The list is read per extension from
  `HKLM\...\CurrentVersion\Group Policy\History\{extension}\<n>` (machine) or `...\Group Policy\<SID>\History\...`
  (user; Windows reads the user's own hive), which session 0's policy writer records. No list: success and an
  empty list. A remote machine name gives `ERROR_NOT_SUPPORTED`. `userenv.spec` and `include/userenv.h`: the exports, the prototypes and the `GPO_FLAG_*`
  and `GPO_LIST_FLAG_*` constants.
- `dlls/wkscli/wkscli.c` (`NetGetJoinInformation`), `dlls/dsrole/dsrole.c` (`DsRoleGetPrimaryDomainInformation`):
  with `HKLM\Software\WineExplorer\Domain` (`FlatName`, `Name`) the machine is reported as a member of that domain;
  without the key, stock behaviour. `wkscli` imports `advapi32` for it.
- `dlls/wkscli/wkscli.spec`, `dlls/netapi32/netapi32.spec` (2026-11-18): `NetJoinDomain`, `NetUnjoinDomain`,
  `NetValidateName` and `NetRenameMachineInDomain` (stubs in `wkscli`, not exported by `netapi32`) are forwarded to
  `wexjoin.dll` (`src/dlls/wexjoin`, docs/DOMAIN_JOIN.md), which asks the domain join engine through its socket.
  Without that dll the forwards do not resolve and the functions are missing, as before for `netapi32`. **Unconditional**.
- `dlls/ntdll/unix/server.c`: the channel to session 0 (`regsrv_*`): obtained from the process's server, a
  table of session 0 key handles that survives a new channel, reopen by path, lost-channel retry; `NtClose` and
  `NtDuplicateObject` (within the process) for those handles. `unix_private.h`: the interface.
- `dlls/ntdll/unix/registry.c`: create and open choose session 0 by the absolute path (machine trees except the
  per-session keys); every other key call, rename included, follows the handle; notification on a session 0
  key is not routed yet. `file.c` (`NtQueryObject`) and `security.c` (`NtQuerySecurityObject`,
  `NtSetSecurityObject`) follow the handle too.

- Change notification on a session 0 key: `protocol.def` field `relay_cookie` of `set_registry_notification` and
  requests `set_registry_relay`, `relay_registry_notification` (handlers and the relay object in `session0.c`);
  `registry.c` keeps a registry-only client's cookies in its notification and reports them through
  `session0_relay_notify`; `process.c` releases a process's relay; `ntdll` registers the relay when it sets up a
  channel and routes `NtNotifyChangeMultipleKeys` on a session 0 key through it.
- `server/request.c`: with `--session0` the server accepts a root-owned prefix (the machine root stays root's);
  `registry.c`: a user's server accepts machine hives owned by the `session0_user` account.
- `server/registry.c` (T2a): session 0 saves a key's own security descriptor as an `#sd=` line (hex); every server loads such a line.

- Domain logon WO 3 (`docs/DOMAIN_LOGON.md`): `programs/wineboot/wineboot.c`
  (`create_volatile_environment_registry_key`): `USERDOMAIN` is the domain `LookupAccountSidW` gives for the token's
  user (the joined domain's flat name for a domain account, this computer for a local one) in place of the
  computer name, for an S-1-5-21 SID only (SYSTEM and the service accounts keep the computer name);
  `LOGONSERVER` stays `\\COMPUTER`.
- Domain logon WO 2 (`docs/DOMAIN_LOGON.md`): `server/token.c` (`sid_is_uac_filtered`) makes the UAC filtered groups
  deny-only in a limited token (`token_apply_filter`, LUA) and in a standard user's token (`token_make_standard`):
  Administrators, the privileged domain groups (RIDs 512, 516 to 521, 526, 527 under a domain SID) and the privileged
  builtin aliases (548 to 551, 556, 569), as Windows' filtered token. `server/accounts.c` reads the domain groups recorded at logon
  (`domain-groups`, `accounts_own_domain`) and counts Domain Admins as the administrator group in `lookup_account`;
  `server/token.c` gives a domain account's logon token the domain's Domain Users (domain SID, RID 513) as owner
  and primary group in place of the fixed `S-1-5-21-0-0-0-513`, and the recorded domain groups;
  `server/registry.c` (`user_is_administrator`) counts Domain Admins, so the logon token is limited and elevation
  goes through the broker as for a local administrator. `dlls/advapi32/security.c` (`LookupAccountSidW`): the
  caller's own SID under the joined domain's SID (`HKLM\Software\WineExplorer\Domain`, `Sid`) is named with the
  domain's flat name. `dlls/secur32/secur32.c` (`GetUserNameExW`, `NameSamCompatible`): `DOMAIN\user` from
  `LookupAccountSidW` of the token's user. The local computer SID scheme is unchanged.
- Domain logon WO 1 (`docs/DOMAIN_LOGON.md`): `server/accounts.c` reads accounts map version 2 (the joined domain
  in the header, `local`/`domain` records; `docs/E1_S4_ACCOUNTS_MAP.md`); lookups and `accounts_own_sid` take a
  record's SID from the record, so a domain account's SID is the domain's.
- T4-0: `server/accounts.c`, `accounts.h` (`accounts_own_sid`), `token.c`, `security.h`
  (`security_init_server_user`, `security_server_user_sid`; `security_unix_uid_to_sid` returns it),
  `registry.c` (HKCU path, user key descriptor, the managed-profile self check), `main.c`: with session 0 a
  server's user SID comes from the E1 accounts map instead of Wine's fixed S-1-5-21-0-0-0-1000.

- T4a: `include/wine/wex_session0.h` (message types `USER_HIVE`, `HIVE_SAVE`, `HIVE_UNLOAD`), `server/session0.c`
  (the hive link on both sides, `user.reg` written by the user's server), `server/registry.c`
  (`session0_load_user_hive`, `session0_unload_user_hive`, saves sent to the agent, the hive's default descriptor,
  the user server's own copy not saved, `flush_registry` ends the link first), `server/protocol.def` (reply
  field `user_hive` of `get_registry_channel`), `server/token.c` (session 0's own user is SYSTEM),
  `dlls/ntdll/unix/server.c` (routing of the process user's hive).

- T2b, the virtual store: `dlls/ntdll/unix/registry.c` (`regvirt_*`; `NtOpenKeyEx` split into `open_key` with a
  virtualize switch), `server.c` (`NtClose`, `NtDuplicateObject`), `file.c` (`NtQueryObject`), `security.c`,
  `unix_private.h`.
- 32-bit view through session 0: `dlls/ntdll/unix/registry.c` (`regsrv_view`: every create and open sent to session 0
  states `KEY_WOW64_32KEY` or `KEY_WOW64_64KEY`), `server/registry.c` (a registry-only client's view flag is
  kept), `server/session0.c` and `include/wine/wex_session0.h` (link version 2 carries the program's machine).

- T6.1, a session id per logon: `server/process.h`, `process.c` (`default_session_id` is a variable),
  `server/session0.c` (`SESSION_ID` message on both sides), `include/wine/wex_session0.h` (the message, the reply's
  `value`, the save message padded to the reply's size).

- T6.2, the session link: `server/session0.c` (the `SESSION_ID` connection stays open; session 0 keeps a list of
  session links and sends orders; a user's server checks `SO_PEERCRED` of every link to session 0 against the
  configured account and group, `connect_session0`), `include/wine/wex_session0.h` (version 4, the order and its
  answer, `ORDER_PING`).

- T5.2, pipes of session 0: `server/named_pipe.c` (a name under `WexSession0\` opens a bridge to session 0; the
  bridge pipe end; session 0's `pipe_bridge_accept`; `FSCTL_PIPE_IMPERSONATE` uses a bridged client's token; a
  `WexSession0\` pipe cannot be created; `FSCTL_PIPE_WAIT` on one returns at once), `server/session0.c` (the `PIPE`
  link message on both sides), `server/async.c` and `file.h` (`create_data_iosb`), `server/session0.h`,
  `include/wine/wex_session0.h` (version 5, `PIPE`).
  E1 R9 (2026-11-13): the named pipe type's generic mapping is the file mapping, as on Windows (`named_pipe_type`;
  it was the standard rights only, so `GA` for SYSTEM in a pipe's descriptor did not grant the read and write rights
  session 0 checks a bridged client for; a local open never checked the pipe's descriptor against these rights);
  session 0 says on stderr why it refuses a bridged open (no session link, the descriptor, the described token).
  Installed machine (2026-11-13): `dlls/ntdll/unix/file.c`, `FSCTL_PIPE_IMPERSONATE` traces instead of printing
  stock Wine's FIXME "impersonating self" (the server impersonates the pipe's client here; a session's
  `services.exe` printed the line on the user's terminal for every forwarded call); `server/session0.c`, a server
  that the launcher did not start does not use a configured session 0, and a user's server releases its session
  link at exit (the leak check printed the object on the terminal).

- T5.3, programs of session 0: `dlls/ntdll/unix/server.c` (a prefix owned by root is used by another account only
  through a running server; `start_server_checked` starts none for it), `server/session0.c` (session 0's own
  programs are in session 0), `server/directory.c` (session 0's directories are not created twice).

- T5.4, services of session 0: `programs/services/forward.c`, `forward.h`, `svcctl_s0.idl` (new; client stubs with
  the prefix `s0_`, `EXTRAIDLFLAGS` in `Makefile.in`), `rpc.c` (remote handles, routing, merged enumerations),
  `services.c` and `services.h` (`is_session_service`, forward mode, no autostart of session 0's services in a
  session), `server/token.c` (`create_service_token` in session 0 for a SYSTEM caller), `server/process.c` (session
  0's own programs run as LocalSystem).

- E1 R9, first server parts (`docs/E1_S18E_R9_SPEC.md` section 3): `server/named_pipe.c` (a pipe end keeps its
  client's session id, `ClientSessionId` connection attribute; the bridge list gains `wexelevate.r9`, allowed only
  for a peer with a session link; a bridged client's session is its server's), `server/session0.c` (the peer's
  session for a bridge; a session id is given back only to the account recorded in `session0.owners`),
  `dlls/kernel32/sync.c` (`GetNamedPipeClientSessionId` asks the server; it was a stub returning the caller's own
  session).

This replaces the ST-04 prototype (`WEX_REGISTRY_SERVER`), which is gone.

## netapi32 and net.exe: account lockout policy (E1-S18e WO-40, 2026-11-11)

- `dlls/netapi32/netapi32.c`: `NetUserModalsGet` level 3 (was a FIXME returning `NERR_InternalError`) and a new
  `NetUserModalsSet` (was a `stub` in the spec; level 3 only, other levels still unimplemented) read and write
  `HKLM\Software\WineExplorer\Elevation`: `LockoutBadCount`, `LockoutDuration` and `ResetLockoutCount` (minutes;
  the API uses seconds, `TIMEQ_FOREVER` is a duration of 0). The key is opened in the 64-bit view, so 32-bit and
  64-bit programs share one policy. Defaults: threshold 0, 30 minutes. Invalid values (threshold over 999, a window
  longer than the duration) return `ERROR_INVALID_PARAMETER`. `netapi32.spec`, `include/lmaccess.h`: the export and
  the prototype.
- `programs/net/net.c`: `net accounts` shows the three lockout lines and sets them with `/lockoutthreshold:N`
  (`NEVER` or 0: no lockout), `/lockoutduration:minutes` and `/lockoutwindow:minutes`. The rest of the Windows
  `net accounts` output (password ages, force logoff, role) is not there. Exit code 2 on an error, as on Windows.
- Test: `scripts/netmodals-lockout-probe.c` (32-bit and 64-bit).

## netapi32 and net.exe: password policy and role (local policy 3b, 2026-11-16)

- `dlls/netapi32/netapi32.c`: `NetUserModalsGet` level 0 (was a FIXME) and `NetUserModalsSet` level 0 keep the
  password policy in the same key as the lockout policy: `MinPasswordLength`, `MaxPasswordAge` and `MinPasswordAge`
  (days, 0xffffffff = unlimited for the maximum), `ForceLogoff` (minutes, 0xffffffff = never) and
  `PasswordHistoryLength`. Windows's defaults when a value is missing (maximum age 42 days, the rest 0 or never).
  Nothing enforces them: the host's PAM owns password length and age. Out of range (length over 256, maximum age
  under a day, minimum age over 998 days or not below the maximum, history over 24) is `ERROR_INVALID_PARAMETER`
  with `parm_err` set to the field. Level 1 (was a FIXME) returns a standalone workstation (role 0, no primary
  controller); `NetUserModalsSet` levels 1 and 2 return `NERR_NotPrimary`, as a machine that is no domain controller
  does. Level 2 get is unchanged.
- `programs/net/net.c`: `net accounts` shows the password and logoff lines and the computer role (WORKSTATION) in the
  Windows order and sets them with `/forcelogoff:{minutes|NO}`, `/minpwage:days`, `/maxpwage:{days|UNLIMITED}`,
  `/minpwlen:N` and `/uniquepw:N`. `/sync` and `/domain` are refused (`ERROR_NOT_SUPPORTED`): they are for domain
  controllers.

## DWM: name of the broker's change event (2026-11-11)

`include/wine/dwm_protocol.h` (a project header in the Wine tree): one new define, `DWM_CHANGE_EVENT_NAME`, the
per-desktop auto-reset event the DWM broker sets when its attribute or thumbnail revision changes. No Wine code
uses it; the broker (`src/programs/dwm`) and the shell's bridge (`src/dlls/wexshell/dwm_bridge.c`) do.

## U1-R0B: package full-name helper (isolated UWP branch, 2026-11-11)

Wine commit `c7be1378` on `codex/uwp-runtime`, based on `c3f59e05`;
not yet integrated into the shared elevation checkout or parent gitlink.
`dlls/kernelbase/version.c`: retain caller capacity before returning required
length, preserve the empty resource-ID field for NULL, and replace fabricated
publisher IDs with UTF-16LE SHA-256 / first-64-bit Crockford encoding. The new
SymCrypt fatal callback cannot return; it raises a fail-fast exception with the
fatal code and termination fallback. `dlls/kernelbase/Makefile.in` reuses Wine's
existing SymCrypt PE static library/include variables. Existing MIT SymCrypt
notices are unchanged; no external runtime implementation was imported.
`dlls/kernel32/tests/version.c` adds buffer/canary, resource separator, publisher
and input regressions. Both-architecture clean candidate build passed; version
tests passed 200 checks per architecture, zero failures, two skips. Codex also
independently checked five native publisher mappings/lengths on each host ABI.
The parent native observation validator is still under review and is not an
accepted general acceptance harness. No packaged identity/activation claim.

## E1-S18e: a binding may be endorsed again for the next attempt (lab only, 2026-11-11)

Only with `WEX_E1S6_TRANSPORT_TEST`. `server/named_pipe.c`, ENDORSE_DIALOG (op 2): an endorsed binding is
no longer refused outright. A further endorsement is accepted when the previous dialog has no running
thread, no receipt was installed, the request id and deadline equal the sealed ones and the attempt number
is the sealed one plus 1 (at most 3). All other checks run as for the first endorsement; the binding then
gets a new dialog id, the new dialog's process and token, and the new sealed tuple.

## E1-S18 review R14: a further logon joins the loaded profile (lab only, 2026-11-11)

Only with the E1S13/E1S10/E1S6 lab defines. `server/registry.c`: `e1s_load_hive` no longer refuses a LOAD
for an account whose hive is loaded with a committed lease; `e1s_join_hive` keeps the loaded bundle and
gives the request its own lease (new lease id, state 1, committed once as before) after checking the exact
account (key, map generation, uid, name), the storage generation, the user SID, the storage on disk and the
token context again. A hive whose setup lease is still uncommitted, or that is loading, unloading or
poisoned, is refused as before. `e1s_unload_hive` gives back only the lease of a joined logon whose setup
failed (state 1 to 2), so the earlier users keep the hive and it can be reaped after them.

## E1-S18e: ENDORSED carries the prefix directory (lab only, 2026-11-11)

Only with `WEX_E1S6_TRANSPORT_TEST`. `server/named_pipe.c`: the ENDORSED message to the verifier carries a
second SCM_RIGHTS descriptor after the dialog's pidfd: the server's `config_dir_fd` (the kernel duplicates
it). The verifier hands it to its profile provisioning helper, so the administrator's profile is created in
this server's prefix without any path from the broker or the user.

## E1-S18e R10: the verifier's receipt installs the consumed record (lab only, 2026-11-10)

Only with `WEX_E1S6_TRANSPORT_TEST` (and Linux); no protocol change. `server/named_pipe.c`:
`get_pipe_caller_binding` op 4 (12-byte payload: `E1R8`, version 1, op 4, the broker's S10 context handle),
once per binding, from the verified broker without a thread token. `install_verifier_receipt` reads one
packet without blocking from the control socket retained at endorsement (`e1s6_control_fd`), requires
SCM_CREDENTIALS of the root peer pinned on that socket, and accepts only RECEIPT (E1R8 type 30: R8 header,
evidence reference, the 220-byte evidence record, canonical account name) whose every field matches the
tuple sealed at ENDORSE_DIALOG and the binding's generations. It builds the kind 4 input from the sealed
tuple and the receipt and calls the existing `token_install_e1s_consumed` with the retained opener process
and token; the validator requires the verifier's pin alive and unchanged map, root and policy generations.
Any failure burns the context. `server/token.c` is unchanged; `WEX_TOKEN_TEST_INSTALL` stays for the S10
harness only.

## E1-S18e R8: BINDING host uid and the corrected dialog desktop rule (lab only, 2026-11-10)

Only with `WEX_E1S6_TRANSPORT_TEST`. `server/named_pipe.c`: the BINDING reply grows to 132 bytes with the
opener's native uid (from its kernel pin) at offset 124. ENDORSE_DIALOG and RECHECK check the dialog's
desktop with `dialog_desktop_ok`: D must be on the session's visible window station (WinSta0), on its secure
desktop for desktop_mode 1 or on the caller's own desktop for mode 2 (docs/E1_S18E_R8_3E_DESIGN.md
section 10). Under `WEX_R8_SERVER_TEST` it traces the window stations it compared.

## E1-S18e R8: ENDORSED from the server to the verifier (lab only, 2026-11-10)

Only with `WEX_E1S6_TRANSPORT_TEST`. `server/sysrun.c` keeps a duplicate of the broker's S6 control
socket at each successful S6 endorsement (`e1s6_control_fd` on `struct process`, server/process.c/.h,
closed when the process is destroyed). `server/named_pipe.c`: a successful ENDORSE_DIALOG (op 2) first
sends ENDORSED (type 16, 244 bytes: R8 header, tuple tail with the new dialog_id, D's pin pid and uid) on
that socket with explicit SCM_CREDENTIALS (server pid, euid, effective system gid under
`sysrun_raise`) and D's pidfd (a duplicate of its kernel pin) as SCM_RIGHTS; a missing socket or a
short send denies the endorsement and retains nothing (docs/E1_S18E_R8_SPEC.md section 6 amendment).

## E1-S18e R8 3d-1/3d-2: ENDORSE_DIALOG and RECHECK operations (lab only, 2026-11-10)

Only with `WEX_E1S6_TRANSPORT_TEST`; no protocol change (the 3e-3 reply VARARG carries `dialog_id`).

* `server/named_pipe.c`: `get_pipe_caller_binding` op 2 (216-byte payload: header, D's process handle,
  pre-endorsement tuple) endorses the consent dialog after the docs/E1_S18E_R8_SPEC.md section 3 checks
  (verified broker without a thread token and with a current S6 registration, binding present and not
  endorsed, D created by the broker, protected, consent.exe image, created suspended and never resumed,
  SYSTEM token, live pin, caller's session and desktop object, tuple fields equal to the binding record,
  current generations unchanged, opener alive with its retained token and ids), retains D, its token
  and ids, the pin pid and the sealed tuple, and returns a fresh `dialog_id`. Op 3 (24-byte payload:
  header, dialog_id) rechecks all of it on the running dialog. The binding record now also retains the
  opener's primary token and ids.
* `server/process.c`, `process.h`: `process_unstarted_suspended`, the created-suspended proof of
  `process_e1s_profile_committable` without the profile list and lease checks.

## E1-S18e R8 3e-2/3e-3: caller desktop and BINDING operation (lab only, 2026-11-09)

Design: docs/E1_S18E_R8_3E_DESIGN.md sections 9 and 10. The only change outside
`WEX_E1S6_TRANSPORT_TEST` is the protocol: `get_pipe_caller_binding` gains a reply
`VARARG(binding,bytes)` (protocol version 980), always empty in shipping builds, and
`NtQueryWexPipeCallerBindingEx` (dlls/ntdll/sec.c) accepts an extended structure carrying a request
payload and a reply buffer (the base structure size keeps working as before). Lab builds only:

* `server/named_pipe.c`: each queued message records the writing thread's desktop (retained, moved
  with the writer into the consumed writer). The writer checks are factored into
  `check_pipe_writer_binding`. An 8-byte payload `E1R8`, version 1, op 1 (BINDING) from the verified
  broker with a current S6 registration, for an opener with a live pin and a writer with a desktop,
  creates one binding record per connection on the server end (five random IDs, the retained opener,
  writer and desktop, the server/root/broker/map/policy generations and the opener's session) and
  returns it as 124 bytes. Released on disconnect and destroy. Denials are audited.
* `server/sysrun.c`, `sysrun.h`: `sysrun_get_s6_generations`, and `sysrun_get_root_generation` /
  `sysrun_get_policy_generation` (a random tag that changes when the stat tuple of the machine root,
  respectively the protected sysrun.conf, changes); the S6 server generation becomes file-static.
* `server/accounts.c`, `accounts.h`: `accounts_get_map_generation` reads the protected map's generation.
* `server/registry.c`: `registry_get_prefix_id` creates the prefix ID on first use; the S13 lease reuses it.

## E1-S18e R8 3e-1: kernel pin for every process (lab only, 2026-11-09)

Only with `WEX_E1S6_TRANSPORT_TEST` (lab builds; production objects unchanged): with the system role
enabled, every new process socket (`new_process`, and the first client accepted on the master socket in
`server/request.c`) gets SO_PASSCRED and SO_PASSPIDFD; `receive_fd` records the first transfer whose
pidfd names the process its credentials name as the process pin and closes every other pidfd.
`process_pin_matches` (server/process.c) checks that the pin is alive and equals the process's unix pid
(for the 3e binding, docs/E1_S18E_R8_3E_DESIGN.md section 9).

## E1-S18e R8 step 3a-3c: protected credentials dialog, loader pin, dialog image (2026-11-09)

Only for a process the verified broker (R13) creates with its own token, no designated parent and
exactly two listed handles; nothing changes for any other process (the shipping click-consent window
passes no handle list). Plan: docs/E1_S18E_R8_STEP3_PLAN.md; contract: docs/E1_S18E_R8_SPEC.md section 3.

* `server/process.c`, `process.h`: `new_process` checks the two handles (one end each of two distinct
  single-instance pipes the broker created, access exactly `FILE_GENERIC_READ` / `FILE_GENERIC_WRITE`,
  no other holder of any of the four ends) and sets and checks `SO_PASSCRED`/`SO_PASSPIDFD` on the
  server end of the process socket, else denies; then records the broker (retained) and the four ends.
  `wex_handle_allowed` refuses a handle to the dialog, its threads or the four ends in any process but
  the broker and the dialog. `any_process` visits every process with an id. Released when the dialog
  dies or is destroyed. Lab trace under `WEX_R8_SERVER_TEST`.
* `server/handle.c`, `handle.h`: the check in `alloc_handle_entry`, global handles and inheritance
  (`inherit_handle`, full table copy); `handles_held_elsewhere`.
* `server/request.c`: `receive_fd` from a protected dialog needs exactly one SCM_RIGHTS fd, one
  SCM_CREDENTIALS and one SCM_PIDFD (`MSG_CMSG_CLOEXEC`), pins pid/uid/pidfd on the first transfer and
  requires the same live process later; a bad transfer or thread linkage kills the dialog.
* `server/named_pipe.c`, `file.h`: `named_pipe_anonymous_end`.
* `server/thread.c`, `thread.h`: `thread_of_process`.
* `server/sysrun.c`: `is_machine_image`; the dialog's first executable image is checked against
  machine-root `system32`/`syswow64` `consent.exe` (`wex_dialog_image`).

## E1-S4: reserved RID 500 for the built-in Administrator (2026-11-09)

Both files are WineExplorer additions to the server (no stock code changed).
`server/accounts.c` reads `builtin_administrator=` from `sysrun.conf` (at most one
line, `valid_name`; a bad line makes the configuration invalid, as for
`admin_group=`; only the root tool `wex-accounts` acts on it) and accepts RID 500
for one non-legacy map record besides the counter RIDs from 1001.
`server/wex_profile_storage.c` treats RID 500 as a mapped account, not legacy.
Details: docs/E1_S4_ACCOUNTS_MAP.md "Built-in Administrator".

## E1-S18e: registry.c reads admin_group like accounts.c (2026-11-08)

The server's administrator-group parser (`admin_group_name` in `server/registry.c`)
disagreed with the accounts-map parser (`read_policy` in `server/accounts.c`): it took
the first `admin_group=` line and accepted an empty or invalid name. Now a repeated
`admin_group=` line, or an empty or invalid name (the same `valid_name` rule as
accounts.c, copied not linked), makes the configuration invalid and nobody is an
administrator; a missing key still means `sudo`, and an unsafe file (not a regular
root-owned file, group/other writable, or a symlink) keeps the `sudo` default.

* `server/registry.c`: `valid_name`, `admin_group_name`, `user_is_administrator`.

## E1-S18e R13: elevated process does not inherit the caller's job or debugger (2026-11-09)

The filtered-admin broker names the caller as designated parent (console and window placement).
Stock `new_process` then also puts the child in the parent's job and attaches the parent's
debugger when it debugs its children, so a caller could stall or kill the elevated process
through them. Now, when the creating process is the verified elevation broker and the request
names a parent and an explicit token, the server skips job inheritance (and its breakaway
check) and debugger inheritance, and refuses such a request that also passes a debug object, a
job list or handle inheritance. Ordinary CreateProcess is unchanged. The broker is recognised
by the actual mapped file (device and inode of the machine-root `system32/wexelevate.exe`), the
system role and its SYSTEM primary token; this check is in production builds (the lab S6 hook
also accepts the test broker image under `WEX_E1S6_TRANSPORT_TEST`). No protocol change.
After review (docs/E1_S18E_R13_REVIEW.md): recognition is decided once, on the first executable
image, and holds only while the process keeps the primary token it had then; the syswow64 broker
image is recognised too; an isolated launch is refused from an impersonating broker thread and
gets no standard handles from the caller. Still inherited for placement: window station and
desktop, a console allocation the broker asks for, and processor affinity.

* `server/process.c`: `isolate` in `new_process`.
* `server/process.h`: `wex_broker_image`.
* `server/sysrun.c`, `server/sysrun.h`: broker image recognition in `sysrun_main_image`,
  `sysrun_process_is_broker`.

## E1-S18e broker storage-generation query (2026-11-08)

Adds broker-only `WEX_HKU_STORAGE_QUERY=12` to existing request 325 (review R3
and the storage-generation gap in `docs/E1_S18_REVIEW.md`). Protocol 979 and all
wire layouts stay unchanged. The broker calls it after S10 issuance and before
LOAD with the LOAD record, storage generation 0. The server checks the S6 broker
gate, the original S10 context and issued token (same checks as LOAD, without
burning the one-shot LOAD attempt), then discovers the S12 generation from its
own `config_dir_fd` with the same no-create validator LOAD uses. Discovery takes
no SID hive lock, never opens or creates `.hive.lock`, opens the hive read-only
and denies missing, unprovisioned, recovery or substituted profiles. LOAD keeps
its nonzero precondition and exact generation comparison.

* `include/wine/wex_profile.h`: op 12 and its contract.
* `server/wex_profile_storage.c`, `.h`: `discover` mode of the reopen and
  `wex_profile_query_generation`; `validate_profile` can open the hive read-only.
* `server/token.c`, `server/e1s_token.h`: `token_query_e1s_profile`.
* `server/registry.c`: op 12 handler.
* `dlls/ntdll/reg.c`: validate op 12's keyless managed=1/nonzero generation reply.
* `dlls/advapi32/tests/wex_hku.c`: normal-server op 12 denial.

## E1-S14b disabled production lease commit (2026-11-08; static only)

Adds broker-only `WEX_HKU_COMMIT_PROCESS=11` to existing request 325; protocol
979 and all wire layouts stay unchanged. It requires the LOAD S6 broker gate,
the original S10/LOAD context bound to the server's lease/request/generation,
state exactly 1, and a local alive child created with that exact S10-issued
token. Initial CREATE_SUSPENDED, never-resumed and single-thread proofs precede
atomic state-2/process-accounting publication. Every denial leaves state intact.
No production define, build enablement or installer policy changes.

Stock-Wine files changed in this package:

* `include/wine/wex_profile.h`: op 11 and four-byte LE child-handle input contract;
  retired op 10 stays reserved and denies.
* `server/token.c`, `server/e1s_token.h`: server-only lease binding in retained
  S10 contexts; read-only broker/context/token/request/server validation and
  installed-primary lineage/authentication/version/shape checks.
* `server/process.c`, `server/process.h`: retain/release the exact explicit
  creation token; validate local process accounting, alive/pre-entry state and
  no prior binding; committed SID lifetime remains busy after primary replacement.
* `server/thread.c`: track initial suspended creation and permanently clear
  eligibility after resume-to-zero or another thread; resuspension cannot restore it.
* `server/registry.c`, `server/e1s_profile.h`: bind LOAD's context, remove the
  unchecked exported internal transfer and lab TEST_TRANSFER implementation;
  validate then atomically publish the lease/process binding. Existing durable
  save, unload, last-user and descendant accounting remain authoritative.
* `dlls/ntdll/reg.c`: validate op 11's keyless managed=1/generation=0 reply.
* `dlls/advapi32/tests/wex_hku.c`: normal-server op 11 denial and cleared outputs
  through both wrappers, including a correctly sized payload.

Project S18 default_transfer_lease now uses op 11; successful LOAD retains its
S10 context until existing commit/rollback cleanup, failed LOAD closes it.
The export fake asserts the context and exact child payload. Harness changes
are exactly `scripts/e1s13_hku_checks.h`, `scripts/lib/e1s13-fixture.sh`,
`scripts/e1s10_token_probe.c`, `scripts/test_e1s10_token.sh` (force thread.o).
See [S14b gate table and complete unrun matrix](E1_S14_LEASES.md#e1-s14b-broker-only-production-lease-commit-2026-11-08).

No build, test, harness, generator, Wine, WSL, VM or service was run; no commit.
The 92 PASS baseline predates this patch. Fake tests and both-ABI old/new lab
cases, actual no-crash-define commit, normal-server Wine tests and S18 end-to-end
execution remain unverified. Other S18 authentication/enablement gaps remain.

## E1-S18 disabled broker Wine-only integration (2026-11-07)

Survey, implementation and verification for Work Package E1-S18 of [E1-S](E1_S_STANDARD_USERS.md).
See [survey, architecture, trust decisions and failure handling](E1_S18_BROKER_INTEGRATION.md). Disabled by default;
unreachable from production broker path (gated behind new lab define `WEXELEVATE_E1S18` and runtime policy `EnableStandardUserElevation`).

Zero stock Wine changes. No changes to `wine/server`, `wine/dlls`, protocol, or Wine submodule files.

Project changes:
* `src/programs/wexelevate/e1s18_broker.h` and `e1s18_broker.c`:
  - Separate supported standard-token branch for `TokenElevationTypeDefault` callers.
  - S1 Negotiated Capability Enforcement: all 10 S1 capabilities (`0x3ff`: `H2_OPENER`, `MESSAGE_PROVENANCE`, `BINDING_V1`, `DIALOG_V1`, `VERIFIER_V1`, `EVIDENCE_V1`, `ACCOUNT_MAP_V1`, `TOKEN_V1`, `PROFILE_V1`, `COMMIT_GUARD_V1`) must be present; missing any capability denies with `ERROR_NOT_SUPPORTED` (50), never falling back to filtered-admin or weaker paths.
  - Runtime policy check: `HKLM\Software\WineExplorer\Elevation\EnableStandardUserElevation` (DWORD, default 0/off).
  - Rejection of inherited environment: `WEXELEVATE_ENV_INHERIT` strictly rejected for standard users with `ERROR_INVALID_PARAMETER` (87).
  - Canonical SHA-256 digest calculations for binding digest (`"E1S1-BIND\0"`), request digest (`"E1S1-REQ\0"`), and environment digest (`"E1S1-ENV\0"`).
  - S17 Prompt Queue & Bound Credential Dialog: serialized queue per session/desktop, FIFO ordering, per-caller (<=2), per-session (<=8), global (<=32) quotas; dialog spawned on `WinSta0\Winlogon`; explicit S1 Kind 2 Confirm answer required; child exit or crash fails closed.
  - S8 Single-Use Evidence Verification & Redemption: verifies 220-byte S1 Kind 3 evidence record against frozen digests, nonce, and Bob host UID; burns reference atomically.
  - S10 Account Token Issuance: dispatches `NtCreateWexAccountToken(WEX_TOKEN_ISSUE)`; verifies returned token is Primary, Full elevation, High integrity, distinct nonzero AuthenticationId, caller session, and Alice SID.
  - S13/S14 Profile Load & Lease: calls `load_e1s_profile(WEX_HKU_LOAD)` to load `HKU\<Alice SID>`, acquires S14 profile lease in state 1 (setup), and publishes Volatile Environment with Alice's 9 variables.
  - S15 Launch Preparation: calls `wex_prepare_launch()`, enforces Bob host UID (`requested_uid == bob_uid`), verifies cwd containment without symlink traversal, builds clean Alice Windows environment and sanitized Bob Unix environment.
  - Suspended Child Creation: verifies held image identity and hash (`verify_image`), creates child suspended in caller's server and session with `CreateProcessAsUserW`, Bob parent attribute, and normal desktop `WinSta0\Default`.
  - Installed Child Verification: queries child token to confirm Alice SID and caller session; arms image read lease on child PID (`pLeaseArm`).
  - Limited Handle Duplication: duplicates `SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION` to caller; transfers profile lease to state 2 (`e1s_profile_commit_process`).
  - Guarded Resume: re-checks caller binding, stop event, and lease event under `table_cs`; calls `ResumeThread` exactly once.
  - Explicit Rollback / Cleanup: on failure at any stage, terminates suspended child, closes remote handle in caller table (`DUPLICATE_CLOSE_SOURCE`), unloads profile lease, closes token, wipes secrets with `e1s18_wipe`, and releases prompt queue slot.
  - Pluggable `struct e1s18_ops` operations table enabling mock injection and stage-by-stage testing without live wineserver.
* `src/programs/wexelevate/main.c`:
  - Hook in `identify_caller()`: standard users (`TokenElevationTypeDefault`) gated under `#ifdef WEXELEVATE_E1S18`, requiring policy enabled and all 10 S1 capabilities present; filtered admin (`TokenElevationTypeLimited`) byte-for-byte unchanged in behavior.
  - Hook in `handle_request()`: routes standard user requests to `e1s18_handle_standard_request()`.
  - Conditionally includes `e1s18_broker.h` and `e1s18_broker.c` when `WEXELEVATE_E1S18` is defined.
* `src/programs/wexelevate/test_broker_e1s18_main.c` and `scripts/test_broker_e1s18.sh`:
  - Native C unit test runnable as root in WSL `wexbuild`.
  - Verifies production binary disabled-by-default behavior and exclusion check.
  - Lab test suite verifies: disabled-by-default policy, capability enforcement across all 10 bits, inherited env rejection, exact 13-stage success ordering, single guarded resume, complete 13-stage failure & rollback matrix, and filtered-admin preservation.
* `scripts/test_sysrun_server.sh`:
  - Added `WEXELEVATE_E1S18` to the production build exclusion check next to existing test defines.

## E1-S17 disabled credential dialog, bound conversation and prompt queue (2026-11-07)

Survey, implementation and verification for Work Package E1-S17 of [E1-S](E1_S_STANDARD_USERS.md).
See [survey, architecture, files and results](E1_S17_CREDENTIAL_DIALOG.md). Disabled by default;
unreachable from the production broker path (gated for S18 integration).

Zero stock Wine changes. No changes to `wine/server`, `wine/dlls`, protocol, or Wine submodule files.

Project changes:
* `src/programs/wexelevate/cred_dialog.h` and `cred_dialog.c`:
  - Pure typed account name validation implementing S4 account-map rules (`wine/server/accounts.c:valid_name`): length 1..63, character set `[a-zA-Z0-9_.-]`, no leading dash, no `.` or `..`, trailing `$` permitted only as last char for machine accounts, rejection of path separators, control characters, quotes, spaces, and markup injection.
  - Secure memory wiping primitive `wex_secure_wipe` using `SecureZeroMemory` on Windows and `explicit_bzero` / non-elided volatile zeroing on POSIX, with buffer verification `wex_is_buffer_zeroed`.
  - Versioned S1 Answer Record (Kind 2, version 1, length 156, required_caps 0x3ff) serialization and verification: matching request ID, attempt, round, index, nonce, binding digest, request digest, and channel ID.
  - Conversation state machine (`INIT -> PROMPTING -> AUTHENTICATING -> CONFIRMED -> CANCELLED / TIMED_OUT / DENIED`). Helper exit never approves: process exit (code 0 or otherwise) without an explicit valid signed-by-binding Confirm message fails closed (`WEX_CONV_STATE_DENIED`).
  - Shared serialized prompt queue (H3b): strictly one active prompt per desktop/session, FIFO queueing, cancellation and deadline timeout handling (timed-out or cancelled entries never approve), and per-caller starvation DoS protection enforcing a limit of at most 2 queued entries per caller (`WEX_PROMPT_QUEUE_PER_CALLER_LIMIT = 2`), at most 8 per session, and at most 32 globally.
* `src/programs/consent/resource.h` and `consent.rc`:
  - Updated `IDD_CREDENTIALS` (260x215) with banner, program name, publisher, prominent Wine-only profile and host-access explanation text (`IDC_UAC_EXPLANATION`: "The administrator account's rights apply inside this Wine prefix only, with no host or root access. The requesting user's host account and files are unchanged."), insecure desktop policy warning label (`IDC_UAC_DESKTOP_WARN`), typed account name edit control (`IDC_UAC_ACCOUNT`), masked password edit control (`IDC_UAC_PASSWORD`), error label (`IDC_UAC_ERROR`), Yes (`IDYES`) and No (`IDNO`) buttons.
* `src/programs/consent/consent.c`:
  - Supported `/broker`, `/credentials`, `/request <id>`, `/token <token>`, `/channel <handle>`, `/pipe <pipename>`, and `/ppid <pid>`.
  - If `/credentials` is invoked standalone or without valid bound broker channel, fails closed with `ERROR_NOT_SUPPORTED` (50).
  - Handles `IDD_CREDENTIALS` with S4 account validation, password masking, immediate buffer wiping, S1 Confirm transmission over bound channel on `IDYES`, S1 Cancel transmission on `IDNO`/cancel, and helper exit fail-closed enforcement.
  - Test hook gated under `#ifdef WEX_CRED_DIALOG_TEST_HOOK` for lab-only input injection and status reporting. Production build contains zero test hook strings.
* `src/programs/wexelevate/test_cred_dialog_main.c` and `scripts/test_credential_dialog.sh`:
  - Native C unit test and test harness runnable as root in `wexbuild` WSL.
  - Verifies production binary disabled-by-default behavior and string-exclusion assertion (no test strings in production binary).
  - Exercises unit test suite in lab binary: account name validation, secure buffer wiping, conversation state machine, early exit denial, binding mismatch denial, cancel/timeout handling, prompt queue FIFO ordering, and prompt queue per-caller limit.
  - Exercises headless Xvfb runs with `scripts/cred_dialog_probe.c` verifying dialog rendering, Confirm action transmission, Cancel action transmission, invalid account rejection, and child kill denial.


Survey, implementation and verification for Work Package E1-S15 of [E1-S](E1_S_STANDARD_USERS.md).
See [survey, architecture, files and results](E1_S15_PROFILE_ENV.md). Disabled by default; nothing
active in normal builds, zero behavioral change for ordinary processes.

* `wine/server/registry.c`:
  When a managed profile is loaded in `e1s_load_hive`:
  Populates `Volatile Environment` subkey on `m->user` with Alice's 9 variables (`USERPROFILE`,
  `USERNAME`, `HOMEDRIVE`, `HOMEPATH`, `USERDOMAIN`, `APPDATA`, `LOCALAPPDATA`, `TEMP`, `TMP`),
  and standard session values (`CLIENTNAME`, `SESSIONNAME`, `HOMESHARE`).
  Marked with `KEY_VOLATILE` and without `KEY_E1S_PERSIST`, isolating it completely from durable
  hive serialization on disk via `e1s_write_keys`.
* `wine/dlls/userenv/userenv_main.c`:
  - `GetUserProfileDirectoryW` and `GetUserProfileDirectoryA`: gated under `WEX_E1S13_HKU_TEST`.
    Queries `NtLoadWexProfileEx(WEX_HKU_QUERY, ...)`. When and only when the effective/supplied
    token is a managed account token whose profile is loaded (`managed == 1 && gen > 0`), reads
    `USERPROFILE` from `Volatile Environment`. When managed but unloaded (`gen == 0`), fails
    closed with `ERROR_NOT_READY`. Unmanaged tokens execute stock Wine logic unchanged.
  - `CreateEnvironmentBlock`: gated under `WEX_E1S13_HKU_TEST`. When the token is managed, forces
    `bInherit = FALSE` (caller environment inheritance rejected) and populates Alice's 9 variables
    from Alice's profile and `Volatile Environment`, avoiding `profiles_dir + username` concatenation.
  - `ExpandEnvironmentStringsForUserW` and `ExpandEnvironmentStringsForUserA`: gated under
    `WEX_E1S13_HKU_TEST`. When token is managed, expands using Alice's managed environment block
    rather than the calling process environment.
* `wine/dlls/shell32/shellpath.c`:
  - `_SHGetUserProfilePath`: gated under `WEX_E1S13_HKU_TEST`. When the token is managed and
    loaded: for `CSIDL_PROFILE` (0x28), returns Alice's S12 profile path directly via userenv;
    for other CSIDLs, queries Alice's `User Shell Folders` and fails closed (`E_FAIL`) if
    missing, never falling back to HKLM or stock defaults.
  - `_SHExpandEnvironmentStrings`: gated under `WEX_E1S13_HKU_TEST`. When expanding `%USERPROFILE%`,
    checks if effective token is managed and expands to Alice's S12 profile path rather than
    appending `GetUserNameW()`.
* `wine/dlls/advapi32/tests/wex_hku.c`:
  Added normal-server test assertions for `GetUserProfileDirectoryW`, `CreateEnvironmentBlock`, and
  `ExpandEnvironmentStringsForUserW`, verifying ordinary process behavior is preserved and `.e1s`
  is never exposed to normal tokens.

Project changes:
* `src/programs/wexelevate/launch_prep.c` and `.h`: Pure, unit-testable launch preparation
  function `wex_prepare_launch` taking explicit same-server inputs, generating clean allow-list
  Windows environment, sanitized Unix environment (Bob's host identities retained, stripping
  forbidden variables `SSH_*`, `LD_*`, `WINE*`, `KRB5*`, `GPG_*`, `DBUS_*`), verifying
  descriptor-anchored working directory without symlinks/traversal, and hard rejection of
  real-UID transitions (`WEX_LAUNCH_PREP_ERR_REAL_UID_UNSUPPORTED`).
* `src/programs/wexelevate/test_launch_prep_main.c` and `scripts/test_launch_prep.sh`: Native C
  unit test harness runnable in `wexbuild` as root, covering allow-list, overrides rejected,
  inherited env rejected, real-UID rejected, sanitized Unix env, and CWD checks.
* `scripts/e1s13_hku_checks.h` and `scripts/test_e1s10_token.sh`: Extended with assertions that
  effective Alice token sees her profile path and variables, while peer sees Bob's.

## shell32, msi: the broker's UDF image refusal message (B39, 2026-11-18)

Wine branch `claude/b39-udf-message` on `6e6bd1a7`. The elevation broker cannot freeze an image on a file system
that gives no read leases (UDF, as a loop-mounted ISO), and refuses it; before, the program saw only the generic
"Request not supported" of ERROR_NOT_SUPPORTED ([KNOWN_BUGS.md](KNOWN_BUGS.md) B39).

* `dlls/shell32/shlexec.c`: the broker's reply error WEXELEVATE_E_NO_IMAGE_LEASE (defined in wexelevate.h in the
  WineExplorer tree; no other failure produces it, and it never crosses back to a program) is recognized end to
  end: `do_error_dialog` shows a dedicated message ("Windows cannot run this program as an administrator from this
  location. Copy it to a folder on the local disk, such as the Desktop, and run it from there.") in the calling
  process (the user's desktop), and both failure exits of ShellExecuteExW map the error back to ERROR_NOT_SUPPORTED
  before returning: with SEE_MASK_FLAG_NO_UI no box is shown, and the program sees only the code. The refusal
  itself is unchanged.
* `dlls/shell32/shresdef.h`, `shell32.rc`: string IDS_SHLEXEC_NO_IMAGE_LEASE (248).
* `dlls/msi/custom.c` (`msi_install_through_broker`): maps the same value back to ERROR_NOT_SUPPORTED; its image
  is always msiexec in the system directory, so the value cannot actually arrive there.

## services.exe: status notifications of session 0's services; SamSs in every session (B45, 2026-11-18)

Wine branch `claude/svc-notify` on `a80a645e`. WineExplorer-specific (the system tier's forwarding, T5.4).

* `programs/services/rpc.c`: `svcctl_NotifyServiceStatusChange` on a forwarded handle (a service of session 0)
  returned `ERROR_CALL_NOT_IMPLEMENTED`; now `remote_notify` checks the access through session 0 (a forwarded status
  query) and a thread (`remote_notify_thread`) queries the status every 250 ms and gives the notification as
  `notify_service_state` does for the session's own services: at once for a state asked for, once per registration,
  not again for the state already notified on the handle; closing the handle ends it without a result.
  `fill_notify` is split into `fill_notify_status`. Office's licensing client (osppc `SLOpen`) needs it.
* `programs/services/services.c`: `always_started` (B44) now holds for every service manager with the system role, not
  only session 0's: SamSs is one of a session's own services and a standard user may not start it, so secur32's
  authentication packages failed in a standard user's programs.

## services.exe, wine.inf: session 0 starts SamSs (B44, 2026-11-17)

Wine branch `claude/b41-b42-acl`.

* `programs/services/services.c`: `always_started`: the services.exe with the system role that does not forward
  (session 0) starts SamSs (lsass) with the auto-start services, as Windows runs lsass from boot. Started on demand
  (secur32's `start_samss`), a service that authenticates during its own start-up asked for it while the startup lock
  was held for that start and failed after the lock's 3 s timeout. WineExplorer-specific (the system role).
* `loader/wine.inf.in`: SamSs in `SafeBoot\Minimal` and `SafeBoot\Network` (lsass runs in Safe Mode on Windows).

## kernelbase, server: key descriptors at creation and inheritance; machine-root file DACLs (B41, B42, 2026-11-17)

Wine branch `claude/b41-b42-acl` on `974f5a00`.

* `dlls/kernelbase/registry.c` (B42): `RegCreateKeyExW`/`A` pass `SECURITY_ATTRIBUTES.lpSecurityDescriptor` to the
  `NtCreateKey` that creates the last key of the path (keys created on the way get inheritance only). Stock Wine
  ignored the argument.
* `server/registry.c` (B42): `key_inherit_sd`: a newly created key whose parent has a descriptor of its own gets the
  parent's inheritable ACEs after its explicit ones, unless its DACL is protected: container-inherit ACEs become
  inherited ACEs (generic rights mapped, plus an inherit-only copy that keeps them), object-inherit-only ACEs become
  inherit-only, no-propagate ACEs apply to this key only. Keys under the built-in default descriptors are unchanged.
  (Wine has no inheritance for any object.)
* `dlls/advapi32/tests/registry.c`: `test_reg_create_key_security` (the descriptor given at creation, inheritance,
  generic rights).
* `server/file.c`, `file.h`, `change.c` (B41, WineExplorer-specific): `sd_system_group_mode`: with the system role, on
  a file whose group is the system group, the ACEs for SYSTEM, LocalService, NetworkService, Administrators and
  Everyone give the group bits of the mode a DACL is turned into (stock: derived from the owner); `sysrun_fchmod`
  runs an elevated caller's `fchmod` with the system group, so the kernel keeps a directory's setgid bit.

## server, ntdll: an administrator's desktop runs elevated in Safe Mode (2026-11-17)

Wine branch `claude/safemode-elevated-desktop` on `82c5b725` (`docs/SAFE_MODE_ELEVATED_DESKTOP.md`). Active only with
the system role (`/etc/wineexplorer/sysrun.conf`) and a root-owned `/run/wineexplorer/bootmode` that says `safe`,
`safenet` or `safecmd`; otherwise nothing changes.

* `server/sysrun.c`, `sysrun.h`: `sysrun_safe_boot()` reads the boot mode file once (root-owned directory and file,
  not writable by others, `O_NOFOLLOW`). In `sysrun_main_image`, a launcher-started root process whose main image is
  the machine root's `explorer.exe` and whose token is elevated becomes the administrator's elevated desktop
  (`SYSRUN_ACCOUNT_ELEVATED`, its token, process and threads protected as an elevated process) instead of being ended;
  every other image keeps the rule before (SYSTEM for the listed system programs, else ended).
* `server/token.c`, `security.h`: `token_make_full()` makes a token the full half (`TokenElevationTypeFull`, High
  label).
* `server/process.c`: the first token of an administrator's session is the full one in Safe Mode, the filtered one
  otherwise (as before); a standard user's is unchanged.
* `dlls/ntdll/unix/sysrun.c`, `env.c`, `unix_private.h`: `sysrun_safe_shell_gate()`: a process the launcher started in
  its `safe-shell` mode drops the system group for good before anything of the prefix is loaded, unless its token is
  the full one.

## wineboot, win32u, services.exe, wine.inf, user32: Safe Mode (2026-11-09, 2026-11-11)

Merged into Wine `development` as `572d4b74` (2026-11-12). `d1119bee` then drops the `todo_wine` on
`BufferedPaintClear(buffer, NULL)` in `dlls/uxtheme/tests/system.c`, which the buffered paint fix made pass.

Wine branch `claude/vintner-boot-integration`, commits `46f3a86e33d` and `d4e95e24dee` on `cf1c29be` (pushed to the
fork on 2026-11-12; WineExplorer's gitlink moves at the merge, `docs/SAFE_MODE_WORKORDER.md` B1-B8). The branch also carries `4a1d6d5a25e`, the buffered paint fix (the
uxtheme section of 2026-11-03 below), and `cdda62d0ad7`, uxtheme's Safe Mode check (below). WineExplorer keeps the boot mode in the root-owned `/run/wineexplorer/bootmode` (`safe`, `safenet` or
`safecmd`); without that file, as in a stock prefix, nothing changes.

* `programs/wineboot/wineboot.c` (`d4e95e24dee`, B5, as measured on the XP VM): in Safe Mode `process_run_key`
  runs only the RunOnce values whose name starts with `*`, leaving the others for the next normal start, and
  `ProcessRunKeys` skips the Run keys. A RunOnce value whose name starts with `!` is deleted once its command has
  ended (whatever its exit code, or if it did not start) instead of before it starts. That applies only to a key
  that waits for each command, which is HKLM RunOnce. XP also leaves HKLM command lines of 260 characters or more
  unrun in the key; that limit is not copied.

* `programs/wineboot/wineboot.c`: `create_safeboot_option_key` reads the file through `\\?\unix\` on every
  `wineboot --init` and creates the volatile `HKLM\System\CurrentControlSet\Control\SafeBoot\Option` with
  `OptionValue` (1 or 2) and, with Command Prompt, `UseAlternateShell` 1, as the Windows kernel does. In a normal
  start it deletes a stray `Option` key. The `SafeBoot` parent is created non-volatile, so `wine.inf` can still
  add its lists below it. WineExplorer-specific (the path); not for upstream in this form.
* `dlls/win32u/sysparams.c`: `GetSystemMetrics(SM_CLEANBOOT)` returns `OptionValue` (0 without the key) instead
  of a constant 0; a value once found is kept for the process.
* `programs/services/services.c`, `rpc.c`, `services.h`: in Safe Mode only services that `SafeBoot\Minimal` (or
  `SafeBoot\Network` with Networking) names, by service name or load order group, are started automatically, and
  `StartService` refuses the others with `ERROR_NOT_SAFEBOOT_SERVICE` (1084), as on Windows. Without a list (a
  prefix older than the lists) nothing is held back. The check is not in `service_start`, which also starts the
  internal `Winedevice` hosts that run the drivers.
* `loader/wine.inf.in`: the `[SafeBoot]` section, added to `BaseInstall`. `Minimal`: EventLog, MountMgr, PlugPlay,
  RpcSs, winebus, wineusb, Winmgmt and E1's `wexelevate`; `Network` adds LanmanServer, NDIS, nsiproxy and
  TermService. `SafeBoot\AlternateShell` is `cmd.exe`. NDIS and nsiproxy share MountMgr's "System Bus Extender"
  group, so no group is listed.
* `dlls/user32/desktop.c`: `PaintDesktop` paints the Safe Mode desktop when `SM_CLEANBOOT` is set (black, "Safe
  Mode" in the corners of the work area, the Wine version centred on the top row, in the caption font smoothed in
  gray), for desktops that WineExplorer's shell does not paint. Written from the XP measurements, not ported.
* `dlls/uxtheme/system.c` (`cdda62d0ad7`, 2026-11-12): `UXTHEME_LoadTheme` loads no visual style when `SM_CLEANBOOT` is set, so
  windows are drawn classic in Safe Mode, in the account's colours, as on XP, whose Themes service no SafeBoot list
  names. The account's theme stays in the registry, untouched, for the next normal start. Before, Safe Mode showed
  whatever style the account had (Open Luna after a normal logon, Wine's own Light style before one).
* Tests: `dlls/user32/tests/sysparams.c` (`SM_CLEANBOOT` equals `OptionValue`, or 0 without the key) and
  `programs/services/tests/service.c` (in Safe Mode, starting the spooler fails with 1084; the service tests,
  whose services are not listed, then stop).

## E1-S14 disabled managed hive leases and persistence (2026-11-07; static only)

Protocol **978 -> 979**, existing request 325 now has a 24-byte generation-bearing
reply; request remains 32 bytes, request count and 88-byte generator limit stay
unchanged. No production enablement or commit. See
[design, survey, statuses and unrun validation](E1_S14_LEASES.md).

* `wine/server/registry.c`: server-local canonical-key/exact-SID lease table,
  S1 fields and trusted ownership handoff; serialized phases and distinct
  conflicts; actual live-user/deleted-descendant/handle-safe unload, periodic
  last-user draining, checked managed save-branch registration and one durable
  saver for flush/shutdown/unload. Managed persistence remains isolated from
  Bob's branches; generic client-file save/unload deny. Detached generation
  proxies replace persistent references from client root caches. Managed save
  serialization preserves values/classes/explicit volatility and denies states
  whose descriptors or links the S13 format cannot restore.
* `wine/server/wex_profile_storage.c/.h`: stable per-SID flock shared with S12
  provisioners; load snapshot/lock/chain rechecks; descriptor-only marker/temp,
  file fsync, rename and directory fsync transaction; SID-wide interrupted-state
  denial without deleting recovery data. Additional crash hook is lab-only.
* `wine/server/process.c/.h`: retain an inventory including pending children and
  final native death; inspect actual primary/thread token references rather
  than token object refcounts. Managed process creation/primary replacement in
  the S13 lab denies absent registration before publication. Bob is unchanged.
* `wine/server/token.c`, `e1s_token.h`: obtain the lease request/server generation
  from the retained, revalidated S10 context, without new client authority.
* `wine/server/e1s_profile.c/.h`, `fd.c`, `file.h`: replace the unload TODO with
  actual manager integration; apply/query temporary-hive security, deduplicate
  file pins and retire unlinked pins only after server inode and anonymous/
  imported-descriptor references end; indeterminate reference checks retain pins.
* `wine/server/protocol.def`, `request_handlers.h`, `request_trace.h`,
  `include/wine/server_protocol.h`: consistent generation field/layout/trace and
  version; actual tools/make_requests regeneration remains unrun.
* `wine/include/wine/wex_profile.h`, `include/winternl.h`, `dlls/ntdll/reg.c`,
  `ntdll.spec`: cache and separate lab controls; private NtLoadWexProfileEx
  generation output with existing export ABI retained and all failure outputs
  cleared. No syscall/thunk table changes or generator-limit increase.
* `wine/dlls/kernelbase/registry.c`: include generation in the existing effective
  query/cache; bounded retired proxy entries avoid concurrent close/reuse and
  add no per-call IPC. Existing normal-client compile gates remain.
* `wine/dlls/userenv/userenv_main.c`: broker-gated managed profile proxies and
  checked successful unload; ordinary stubs retain their existing behavior.
* `wine/dlls/advapi32/tests/wex_hku.c`: normal-server denial/output clearing for
  all ten operations and both wrappers, including generation.

Project changes extend the existing S13/S10 harness, fixtures and probe checks,
update the shared `tools/wex-profile` descriptor cleanup, and add the S14 note
and decision-log status. All tests remain unrun in this sandbox.

## E1-S13 disabled managed HKU load (2026-11-07; static only)

S13 lab-failure repair (2026-11-07, uncommitted, static only):

* `wine/dlls/kernelbase/registry.c`: make `RegOpenCurrentUser` validate/clear its
  output and call `RtlOpenCurrentUser`. Remove self-impersonation and the empty
  predefined-HKCU fallback. Under enforced security, the former manufactured an
  Identification token that could not open itself; the latter then returned
  `HKEY_CURRENT_USER` as success, causing native key queries to fail. The RTL
  path resolves the effective user without changing impersonation and retains
  its compile-gated S13 QUERY/CURRENT checks. Ordinary callers use the existing
  RTL `NtCreateKey` path. Server authorization and managed caches are unchanged.
* `wine/dlls/advapi32/tests/registry.c`: query the returned current-user handle
  with `NtQueryKey(KeyNameInformation)` so pseudo-handle success is detected.
* `wine/server/accounts.c`: root-tool-only protection diagnostics identify the
  rejected directory/file and metadata predicate, including actual/expected
  map GID. Server replies/logging and all protection predicates remain intact.
  The shared provider also serves the project `wex-accounts` tool.

Project repairs add both-access-mask/no-impersonation/Identification-denial S13
probe checks; distinguish writer-lock contention from unsafe metadata in
`tools/wex-accounts`; and prevent the S10/S13 fixture from enabling automatic
account writers during user creation. Setup retains autosync by default; the
fixture passes `WEX_ACCOUNTS_AUTOSYNC=0`, uses its newly built account tool for
initialization, and refuses active foreign account units. See
[cause, evidence and unrun validation](E1_S13_LAB_FAILURE.md#static-repair-2026-11-07).

S12/S13 independent-review repair (working tree only, static review):

* `wine/dlls/kernelbase/registry.c`, `wine/dlls/ntdll/reg.c`: compile automatic
  current-user/classes hooks only with `WEX_E1S13_HKU_TEST`, including the
  kernelbase WoW64 union helper and explicit-token classes path. Normal registry
  calls no longer issue S13 queries. Keep query status separate from the managed
  flag: successful unmanaged replies and disabled-server replies may use stock
  paths; indeterminate token/query failures in the lab still deny. No permanent
  process verdict that could survive impersonation or token changes is cached.
  A missing private export reports PROCEDURE_NOT_FOUND and malformed successful
  replies report DATA_ERROR, keeping both out of the disabled-server fallback.
* `wine/dlls/kernelbase/registry.c`: cached managed roots request explicit
  `KEY_ALL_ACCESS`, retrying only ACCESS_DENIED with `KEY_READ`. Below-High
  read-only access can pass existing DACL/MIC checks without implicit maximum
  rights. Server `registry.c` and its maximum-access denial are unchanged.
  Record the raw-handle lifetime/close-reuse limitation for S14 in the cache
  comment; no invalidation/unload implementation is introduced.
* `wine/server/e1s_profile.c`: cache one verified unmanaged ancestry, with at
  most 129 pinned directory descriptors. Each hit rechecks every `..` edge by
  device/inode/mount identity, including the terminal root edge. Replacement,
  new security registration and failed verification discard the cache; a cold
  walk that cannot prove absence of a managed ancestor denies. Repeated opens
  avoid ancestor opens/closes and repeated secured-inode scans, while retaining
  per-edge statx work. No lexical profile-path bypass is added.

Project handoff: `scripts/test_e1s10_token.sh` forces both ntdll/kernelbase PE
registry objects with the S13 test define and relinks both ABIs only for S13.
It checks the wide union marker in lab/normal kernelbase DLLs. Existing dirty
S10/S11 fixture work is preserved. No build, runtime, benchmark or acceptance
claim; follow-up cases and limitations are in [the S13 report](E1_S13_HKU_LOAD.md#s12s13-review-repair-2026-11-07).

Protocol **977 -> 978**, appended request **325** `load_e1s_profile`.
Normal builds deny every operation. No installer, production caller, service
or environment switch enables it. See [survey, ABI and test handoff](E1_S13_HKU_LOAD.md).

* `wine/server/protocol.def`, `request_handlers.h`, `request_trace.h`,
  `include/wine/server_protocol.h`: fixed 32/16-byte request/reply, redacted
  48-byte storage reference, tables, unions and layout assertions. Existing
  88-byte protocol/generator limits stay unchanged; hand edits need regeneration.
* `wine/include/wine/wex_profile.h`, `include/Makefile.in`,
  `include/winternl.h`, `dlls/ntdll/reg.c`, `ntdll.spec`: pointer-free private
  `NtLoadWexProfile` PE wrapper, cleared outputs, managed current-user open
  without absent-key creation. No syscall/WoW64 thunk-table slot added.
* `wine/server/token.c`, `e1s_token.h`: server-only S10 account provenance,
  copied through token duplication, retained original issuance object, shared
  unchanged S10/S6 broker gate, one-shot profile attempt and repeated current
  S4/caller/deadline/endorsement validation. No ordinary token identity changes.
* New `wine/server/wex_profile_storage.c`, `.h`, `server/Makefile.in`: move
  S12's existing native implementation into shared server sources, preserving
  the tool via thin `tools/wex-profile/profile.c/.h` includes. Add a no-create,
  no-seed, no-cleanup reopen/recheck API with distinct absent-storage result
  and provisional held-inode exclusion. S12 provisioning remains separately
  gated; no server request invokes it.
* `wine/server/registry.c`: validated exact-SID HKU and `_Classes` registration,
  explicit Alice/SYSTEM/Administrators owner/DACL/High descriptors, inherited
  managed defaults, strict bounded relative text-hive load and failed-load
  rollback. Dynamic private HKCR union reads user-over-machine values/names;
  writes select Alice's classes. No Bob-default or startup/save-branch edits.
  Loaded roots reject deletion/unload; flush reports unsupported until S14.
  Union rename/notifications fail explicitly; managed implicit maximum-access
  opens below High integrity deny without changing Bob's default MIC path.
* New `wine/server/e1s_profile.c`, `.h`, plus `file.c` and `fd.c`: descriptor
  anchored Windows SD application/fsync/query-back on S12 storage and existing
  children, private inherited descriptors on later Wine opens/creates under
  registered parents, held-inode authority rather than standalone xattr trust,
  and open checks before truncation/disposition. Preserve Bob's Unix ownership
  and private modes. Native same-UID access remains the accepted limit.
  Internal `e1s_profile_unload_s14()` fails closed and keeps state until exit.
* `wine/dlls/kernelbase/registry.c`: separate managed HKCU/HKCR cache keyed by
  SID, TokenId and ModifiedId; effective-token view selection, explicit-token
  classes opens and shared WoW64 classes-cache handling. Bob's legacy cache
  and ordinary machine HKCR behavior are retained.
* New `wine/dlls/advapi32/tests/wex_hku.c`, tests `Makefile.in`: normal-server
  denial/output-clearing tests for every operation and malformed API lengths.
* `wine/dlls/userenv/userenv_main.c`: managed tokens open only pre-registered
  hives through the broker gate; ordinary default-build load stubs stay intact.
  Managed unload returns S14's unsupported result, never a false success.

Project lab additions: `scripts/test_hku_load.sh`, `lib/e1s13-fixture.sh`,
`e1s13_hku_probe.c`, `e1s13_hku_checks.h`; conditional S13 extensions in the
existing S10 probe/harness and updated protocol pin. Existing S10/S6/sysrun
work was preserved. This S13 pass made no build/runtime claim or commit; another
writer committed the in-progress tree (see the S13 note). S14/S15/S18 still gate
managed launching and durable profiles.

## E1-S12 disabled prefix profile storage (2026-11-07; static only)

Zero additional stock Wine changes. New `tools/wex-profile/profile.h`,
`profile.c` and `wex-profile.c` define a default-denied native storage API and
an explicitly compiled `WEX_E1S12_PROFILE_TEST` lab driver. They consume S4's
existing account snapshot type without changing accounts.c, tokens, registry,
userenv, shell32, protocol, server startup or Bob's ordinary profile behavior.
No production installer, service, capability or runtime switch enables it.

SID/incarnation storage, descriptor/mount/mapping checks, Bob-only Unix modes,
bounded offline default seeding, private temp recovery, no-replace atomic
publication and Alice/SYSTEM Windows ACL intent are documented in
[E1_S12_PROFILE_STORAGE.md](E1_S12_PROFILE_STORAGE.md). S13 still must apply and
verify Windows ACLs and load HKU; S14 owns leases/persistence. The S1 lease
fields are reserved and zero. `scripts/test_profile_storage.sh` supplies a
root-only temporary-root lab with crashes, contention and substitution cases.
Only static review, shell syntax parsing and whitespace checks here; Qwen must
compile and run the fixture in wexbuild. No Wine source was changed or commit made.

## E1-S6 acceptance diagnostics (2026-11-07; static only)

Round-3 follow-up: the control import failure is a project-side zero access
mask passed to Wine's existing `alloc_file_handle` path. Both wexhost imports
now request only `FILE_READ_ATTRIBUTES`, attributes zero. No further stock Wine
files, protocol layouts or access checks change. Project-only diagnostics
capture actual NTSTATUS/syscall errno (including private child failures),
D-Bus errors and bounded escaped native exception text/method context; late
child injection validates kill/wait instead of accepting their failure.
See the round-3 section of [E1_S6_ACCEPT_REVIEW.md](E1_S6_ACCEPT_REVIEW.md)
for evidence and the static re-review of all later cases. Runtime remains open.

`wine/server/named_pipe.c` and `wine/server/sysrun.c`: add distinct denial-site
audits under WEX_E1S6_TRANSPORT_TEST. Split existing combined comparisons without
relaxing authority, consumed-writer, image, token, generation or FD checks.
No protocol or token factory changes. Project fixture corrections, complete
route inventory and unresolved original failure attribution are recorded in
[E1_S6_ACCEPT_REVIEW.md](E1_S6_ACCEPT_REVIEW.md). Force rebuild named_pipe.o with
the test define too. No build, runtime acceptance or commit.

Follow-up: `sysrun.c:e1s6_get_fd` additionally distinguishes control/pin handle
lookup, FD-object lookup and F_DUPFD_CLOEXEC failure, recording NTSTATUS/errno
under the same test gate. Project broker I/O/image failures and native child
exit/proc/packet failures have finer gated diagnostics too. The exact failure
output is now read; error 13 still does not identify its underlying denial site.

## E1 combined-build/review repairs (2026-11-06; static only)

`wine/server/sysrun.c`: cast the S6 retained `grab_object` result to
`struct token *`, use `F_DUPFD_CLOEXEC` for lab transport fd duplicates and make
lab read/send/format-size comparisons explicitly signed/unsigned as appropriate.
All endorsement implementation remains behind WEX_E1S6_TRANSPORT_TEST/Linux.
`wine/server/token.c`: the restricted null-SID group allocation now reserves
at least `sizeof(struct group)` (the original allocation ended at one SID
subauthority, smaller than its declared C object), addressing the combined
build's array-bounds warning without changing the logical SID. The S10 factory,
context and fixture remain behind BOTH S10/S6 test defines; no further uncast
object-reference assignments were found in those gated blocks.

Project repairs: collision-free S7 `RES_*` names; worker executable-pin closure;
fixed prompt and bounded four-second failure/decoy policy, with S8's shared
attempt/concurrency path; locked CANCEL and per-request cancellation audit;
explicit D-Bus reply fd lifetime and pidfd-checked retained proc-directory
executable validation; MinGW-only S10 probe headers/GetProcAddress casts.
Native regression cases, production-exclusion assertions and clean-wexbuild
handoffs updated. No defines added to build/install files; no build/runtime
acceptance or commit. Full per-item verdicts and Qwen handoff:
[E1_BATCH_REPAIR.md](E1_BATCH_REPAIR.md).

The S4 review removal of `sync_account_map()` from wexhost `user_create()` is
intentional production behavior: its unprivileged fork could not run the
root-only tool. Do not re-add it. Enabled provisioning runs sync; the root path
unit, retry timer and oneshot service maintain it later. Non-systemd/custom-path
hosts need equivalent explicit root lifecycle integration, as S4 documents.

## E1-S10 disabled account-specific server token (2026-11-06)

S11 prerequisite review repair (2026-11-07, static only):
`server/token.c:e1s_install_consumed` now releases and clears its caller/primary
references immediately if the post-grab caller validation fails. The context
stays consumed and validator-cookie ownership still transfers only on success.
Existing lab guards are unchanged. Runnable matrix and remaining evidence:
[E1_S11_TOKEN_TESTS.md](E1_S11_TOKEN_TESTS.md).

`wine/server/token.c`, new `server/e1s_token.h`, `server/Makefile.in`: constrained
Primary/Full/High account token, explicit S4 user/owner SID and primary GID,
fresh administrator membership, fixed supported administrator privileges and
SYSTEM/account default DACL. Fresh H2a AuthenticationId and derived logon SID;
caller's session, no host identity change. No linked/getuid-admin/SYSTEM-SID-swap
factory. Re-resolve through `lookup_account` twice and compare incarnation,
generation and trusted snapshot. S4 supplies primary GID and mapped admin
membership, not arbitrary supplementary-group SIDs. Existing duplicate/child
propagation and standard-session linked-token/grant denials are unchanged.

Require elevation enforcement, protected system role, privileged sysrun
connection, SYSTEM, enabled SeTcbPrivilege, no impersonation, S6's actual broker
image/registration and unchanged retained primary/TokenId/ModifiedId. Negotiated
contexts are broker-process/server-connection scoped. Installed records retain
the original caller/primary, exact S1 request/reference and expiry; issuance
burns them before validation/lookup/allocation. Internal consumed-record handoff
requires a trusted authority/lifecycle validator. S18's real S8 redemption and
producer/validator are unwired. The only current producer is explicitly
synthetic and requires both WEX_E1S10_TOKEN_TEST and WEX_E1S6_TRANSPORT_TEST on
Linux. Normal builds deny all operations; no production capabilities or caller.

`wine/server/protocol.def`, `request_handlers.h`, `request_trace.h`,
`include/wine/server_protocol.h`: append `create_e1s_account_token` (number 324),
protocol **976 -> 977**, fixed 32-byte request/24-byte reply. Existing 88-byte
maximum and `tools/make_requests` limit remain sufficient and unchanged.
Canonical kind-4 input is 188 bytes plus 16-byte connection-local evidence ref;
kind-5 output is 136 bytes on success or 108 on failure (empty SID, zero result
fields). Test installation is exactly 268 bytes. Generated artifacts updated
by hand; regeneration remains unverified. `server/trace.c` adds byte-count-only
redaction selected by the protocol's `e1s_token` varargs type, preserved by the
generator rather than dumping account/nonces/references.

`wine/dlls/ntdll/sec.c`, `ntdll.spec`, `include/winternl.h`: private
`NtCreateWexAccountToken` export via the existing WoW64-aware server transport;
bounded byte buffers, output clearing and unexpected-handle cleanup. New
`include/wine/wex_token.h` and `include/Makefile.in` define/inventory byte sizes,
operations and LE helpers. Token handles are non-inheritable broker-only
TOKEN_ASSIGN_PRIMARY|TOKEN_DUPLICATE|TOKEN_QUERY; no handle goes to the caller.
`dlls/advapi32/tests/wex_token.c` and its `Makefile.in` add ordinary/unnegotiated
denial and failure-clearing tests. New project probe
`scripts/e1s10_token_probe.c` runs as the explicitly staged broker test image,
using real S6 endorsement and a retained standard peer for identity/session,
duplicate/fresh-logon and negative issuance controls.

No S5–S8 broker/wexhost/native transport or existing server process/sysrun/
named-pipe/account-provider edits were changed by S10. No accounts.c hook was
needed. Full wire/authority details, exact file inventory, Qwen WoW64 build and
lab handoff, probe matrix and unverified items:
[E1_S10_TOKEN.md](E1_S10_TOKEN.md). Static review, protocol table/layout checks
and Git whitespace checks only. No generator, build, WSL, VM or runtime tests;
no S9/S11 acceptance evidence, production enablement or commit.

## E1-S8 disabled native evidence and quotas (2026-11-06)

Zero additional stock Wine changes. Connection-owned, single-use S1 evidence,
service-wide bounded attempt/deadline/failure/concurrency accounting and generic
errors live in the new native S6 component `tools/e1s6/evidence.py`. The root-only
component client and `scripts/test_evidence.sh` remain isolated lab work. No
existing broker, server, wexhost, S4 or S7 source is edited; no production startup,
capability or installer enables the component. S18's required native calls and
endorsed-channel framing, test coverage and unverified items:
[E1_S8_EVIDENCE.md](E1_S8_EVIDENCE.md). Static review only; no build/runtime tests.

## E1-S7 disabled native PAM worker (2026-11-06)

Zero additional stock Wine changes. The worker compiles the existing S4
`wine/server/accounts.c` provider unchanged. New native worker/protocol,
supervisor and disposable PAM tests live under `tools/e1s7` and
`scripts/test_pam_worker.sh`; the only transport hook is in the existing native
`tools/e1s6/e1s6-lab.py` fixture. No broker/wexhost/server edits, PAM installation
or production enablement. Static review only; Qwen build/runtime handoff and
limits: [E1_S7_PAM_WORKER.md](E1_S7_PAM_WORKER.md).

## E1-S6 disabled endpoint/metadata transport, statically reviewed (2026-11-06)

Independent post-import review follow-up (2026-11-07; uncommitted/static only):

- Finding 1, real: `server/sysrun.c` independently requires control/data
  SOCK_SEQPACKET peers to have root UID, the same positive kernel PID and two
  live SO_PEERPIDFD pins before group raise; unsupported options deny. Wexhost
  checks both against its unique root bus owner and imports a third minimal,
  non-inheritable metadata handle at previously reserved sideband input offset
  16. The 96-byte sideband and native endorsement output size are unchanged;
  broker PID/session overwrite 16..23 on output. Rebuild both components together.
- Finding 2, real: `server/sysrun.c` stages server/broker generations and the
  grabbed primary/TokenId/ModifiedId locally; publish only after full send
  success and group drop. Failure preserves prior process state and releases
  the staged reference. This follow-up changes no other stock Wine file.
- Finding 3, not real: existing `named_pipe.c:1861-1868` closes all partially
  allocated result handles on error. No change to that file.
- Finding 4, real, project lab only: cap native server history at 4096; close
  dead pidfds on tick/insertion, retaining bounded replay tombstones. Check
  server and broker history capacity at insertion as well as Open; final cleanup
  skips closed pins.
- Finding 5, unpolled read confirmed, flakiness unproven, project lab only:
  poll control for at most one second within the existing absolute deadline;
  timeout/error denies. Normal broker data follows synchronous endorsement
  send success, so the report's scheduling-jitter explanation is not established.

Existing test defines and GPL-compatible notices remain. No production
enablement, protocol/generated layout or acceptance assertion changes. Static
review/whitespace checks only; Qwen must rerun the complete transport wrapper
as root in clean wexbuild (302 PASS expected), including both ABIs and normal
shipping controls. Evidence, cleanup reasoning and extra failure/stress probes:
[E1_S6_TRANSPORT.md](E1_S6_TRANSPORT.md#independent-post-import-review-fixes-2026-11-07-static-only).

`wine/server/sysrun.c`, `sysrun.h`: `sysrun_e1s6_endorse` is enabled only with
WEX_E1S6_TRANSPORT_TEST. First mapped executable device/inode must match the
machine-root broker (including the harness's exact test-broker name). Require
the existing protected system role, privileged sysrun connection, SYSTEM
service account, enabled SeTcbPrivilege and no thread token; S3 checks precede
the helper. Kernel socket creator UID/PID must match this process's native
identity. Server/broker CSPRNG generations are server-owned; re-registration
revokes the old broker generation. Renewals compare the retained primary object
and TokenId/ModifiedId. The server sends bounded metadata directly on a private
FD, with kernel-checked effective-wexsys SCM_CREDENTIALS, then drops its group
and closes local duplicate FDs. No credentials, authentication Boolean, token/
profile creation or launch operation is added.

`wine/server/process.h`, `process.c`: initialize first-image/role markers,
broker generation and retained registration primary-token reference; release
that reference on destruction. Existing process/token creation is unchanged.

`wine/server/named_pipe.c`: optional 96-byte lab sideband on the existing
get_pipe_caller_binding request. Require actual opener == consumed writer,
equal unchanged primary objects/IDs and no open/write impersonation, then
endorse. Shipping builds deny this sideband. Empty-input query, reply layout
and four non-inheritable handle rights are unchanged. No protocol.def,
generated protocol, ntdll, export or request-number changes; an old server's
binding reply cannot replace the absent native endorsement and fails closed.

Project wexhost adds a private system-D-Bus handshake, unique-owner/kernel
process pins, metadata-only FD channel and native child stub behind the same
define. Native/WoW64 slots append in matching order. Root verifier/bus policy
are temporary lab fixtures; no production startup enables them. Complete
protocol/file list, Qwen VM B procedure and outstanding verification:
[E1_S6_TRANSPORT.md](E1_S6_TRANSPORT.md). Static review only: no build, Wine,
WSL, VM, bus or kernel validation. Standard-user error 50 remains; no S1
readiness capability is advertised.

## E1-S4 protected account/SID provider implemented, statically reviewed (2026-11-06)

`wine/server/accounts.c`, `accounts.h`, `Makefile.in`: compile the private,
currently unused `lookup_account(name, uid, negotiated_caps, result)` provider.
No ordinary logon/SID/token path changes, protocol additions, capability
advertisement or standard-user elevation enablement. The API requires the S1
ACCOUNT_MAP_V1 bit, returns canonical local/NSS identity, incarnation, SID,
primary GID, fresh one-group administrator membership and map generation, and
zeros output on failure. Distinct private statuses cover unknown/tombstoned,
NSS mismatch/error, SID collision, unreadable/unprotected/invalid map, missing
administrator group, unsupported account, legacy conflict and absent capability.
The existing sysrun raise/drop helpers scope reading of root:wexsys data.

The root-only `tools/wex-accounts/wex-accounts.c` shares that parser/provider,
allocates random nonzero 128-bit incarnation IDs and persistent monotonic RIDs,
retains tombstones, serializes writers and publishes by fsync/atomic rename.
Authority is `/etc/wineexplorer/accounts.map` (0640 root:wexsys) beside protected
sysrun.conf: the group-writable machine root cannot protect an authority from
replacement. An explicit initial legacy user keeps the current local_user_sid;
no automatic migration or reuse of that SID occurs. Explicit retirement and
rename operations supply lifecycle assertions NSS cannot infer. Same-name/UID
deletion/recreation between syncs still requires retirement/absence notification;
this and policy/endpoint readiness continue to gate production advertisement.

`scripts/setup-machine-root.sh` installs/syncs at the end of enabled system-role
provisioning and preserves the protected administrator-group setting;
`installer/package-wine.sh` stages the native production tool and root systemd
path, timer and oneshot units. Provisioning enables them for default paths;
the ineffective unprivileged wexhost hook was removed. Automatic sync is
asynchronous and explicit root lifecycle coordination is still required.
Lookup checks only the selected NSS identity, with reentrant growing buffers;
the map retains its 1 MiB limit and sync has a bounded snapshot. First publication
uses a durable pending map for recovery, access ACLs are rejected, and stale
writer temporaries are removed under the lock. Test-only CLI/NSS/self-UID controls
are compiled only with WEX_ACCOUNTS_TEST, with no production environment hook.

Format, API/status numbers, lifecycle limits, provisioning inputs and Qwen
handoff: [E1_S4_ACCOUNTS_MAP.md](E1_S4_ACCOUNTS_MAP.md).
`scripts/test_accounts_map.sh` supplies the disposable root fixture and negative
cases. Only source/cleanup inspection, whitespace checks and Git Bash `bash -n`
on setup, packaging and the new fixture were performed here.
Unverified: all builds/linking and test execution, real NSS/group expansion,
server sysrun/group permissions, both client architectures and regression
controls, setup/package/update and AccountsService integration, writer races,
crash/durability/error recovery, actual ACL behavior, production hook exclusion
and complete lifecycle notification coverage. No guest or WSL execution.

## E1-S3 consumed-message writer binding implemented, statically reviewed (2026-11-06)

This extends E1-H2b below under `E1_S_STANDARD_USERS.md` section 7 row 3
and `E1_S1_CONTRACTS.md`. No build, generator run or runtime validation was
possible in this sandbox; none of the historical H2 results validate S3.

`wine/server/named_pipe.c`: `queue_message`, shared by ordinary writes and
FSCTL_PIPE_TRANSCEIVE, captures the submitting process, its primary-token
reference, TokenId/ModifiedId and the presence of an explicit thread token.
Capture is limited to client-to-server traffic whose client end has the H2
opener retention. It does not change ordinary pipe impersonation policy.
The server end retains that record before freeing the consumed message, in
both read fast/copy paths. Only its first accepted read, in message read mode,
consuming exactly one complete message, establishes valid provenance. Partial,
byte-stream/mixed, missing or superseded reads cannot establish it; a subsequent
accepted read invalidates it even if cancelled. Queuing another write does not
replace the consumed record. Disconnect/destruction clears consumed references
and buffered writer references; listener reuse resets read state. Cancelled,
discarded and destroyed messages release their references through `free_message`.

The private `get_pipe_caller_binding` gate and server-end FILE_READ_ATTRIBUTES
check are unchanged. It now requires valid consumed provenance and allocates
four checked, non-inheritable handles: opener and writer processes with the
existing query/synchronize rights, and their primary tokens with TOKEN_QUERY.
Every partial allocation is unwound; no handles are published before all four
succeed. The reply retains the original opener fields and appends writer
process/token handles, captured writer TokenId/ModifiedId, version 1 and writer
flags (VALID=1, IMPERSONATED=2, TOKEN_CURRENT=4). TOKEN_CURRENT compares the
retained writer primary object and IDs with its process at query time. The
opener current flag also checks TokenId, in addition to object and ModifiedId.
Flags report facts for broker policy; a mismatched writer does not globally
change pipe behavior.

`wine/server/protocol.def`, `wine/include/wine/server_protocol.h`,
`wine/server/request_handlers.h`, `wine/server/request_trace.h` and
`wine/tools/make_requests`: request remains 16 bytes; reply grows from 56 to
88 bytes (including the existing alignment gap at offset 20). New offsets are
56/60 for writer handles, 64/72 for writer LUIDs and 80/84 for version/flags.
The generic request/reply limit grows from 72 to 88 bytes (`pad[22]` and
`$max_req_size = 88`). SERVER_PROTOCOL_VERSION increases from 975 to 976.
Generated declarations, offset/size assertions, constants and trace fields
were edited by hand using the generator's layout rules; all protocol users
must be rebuilt together.

`wine/dlls/ntdll/sec.c`, `wine/dlls/ntdll/ntdll.spec` and
`wine/include/winternl.h`: add the private
`NtQueryWexPipeCallerBindingEx(HANDLE, WEX_PIPE_CALLER_BINDING *)` export.
The caller initializes Size to sizeof the native-layout output, then owns
all four handles on success. Version/required handles are checked; failed
requests or unsupported replies leave zero output for a correctly sized
buffer, and unsupported successful replies have their handles closed.
This structure is not the complete E1-S1 wire record. WoW64 uses the existing
PE-side server transport and explicit handle conversion. The old nine-argument
export retains its ABI, delegates to Ex and closes the extra writer handles;
it now shares the consumed-read requirement. The broker resolves only Ex,
so an old ntdll denies; protocol negotiation and the reply version also deny
old servers. The broker's external-SDK lab build mirrors the native structure
in `src/programs/wexelevate/main.c`.

`wine/server/token.c`: successful `token_assign_label` and default-DACL
replacement (including clearing) allocate a fresh ModifiedId. DACL allocation
precedes replacement, so allocation failure preserves the previous DACL/version.
Successful token object security-descriptor updates, filtering/standard-token
mutation helpers and authentication-ID copying also advance ModifiedId.
Existing privilege adjustment/disable-all tracking remains. Construction of
an unchanged duplicate preserves the source version after label copying, as
before; a different token object still has its own TokenId. The LUID allocator
now carries low-part overflow into the high part. No working session/owner/
primary-group setter is added; the public TokenSessionId stub remains outside
this package and cannot establish a different logon/session.

Broker policy now requires exact version/flags, no impersonation at open or
write, equal retained opener/writer process and primary-token objects, equal
captured TokenId/ModifiedId at open and write, current token flags, and matching
current primary statistics. Existing nonzero AuthenticationId, pipe/primary
logon/session equality, PID/object and liveness checks remain. Standard/full
callers remain unsupported. S5 still owns checked reversion and complete
precommit revalidation; S3 does not enable standard-user credential elevation
or claim the full S1 record, host/session generations or endpoint registration.

Lab-only `scripts/wexelevate_probe.c` adds bounded `provenance` modes for
self/transceive controls, post-open impersonation through write/transceive,
an inherited duplicate written by a different live process through both routes,
and default-DACL change-then-restore. `scripts/test_sysrun_server.sh` runs each
in both client architectures and checks mismatches never reach the consent
stub. These client-controlled sequences need no broker/server mismatch barrier;
no production hook was added. The probes retain their existing GPL headers.

Static checks: whitespace checks in both repositories, Git Bash `bash -n` on
the lab harness, all 648 protocol request/reply layouts and 1,242 field offsets,
size/limit consistency, native helper/broker layout agreement and cleanup/path
inspection. Unverified: compilation/linking (server, ntdll, broker, probes and
both architectures), exact generator reproduction, all new/existing lab tests,
actual transceive routing, prompt exclusion, token-version change/restore,
partial/oversized/mixed reads, queued second-message attribution, cancellation,
disconnect/reconnect/instance reuse, caller death, reference/handle leak counts,
each partial handle/allocation failure, wrong-object/old/short-reply injection,
installed binary/source identity and production-image hook exclusion. A trusted
fixture must still cover integrity-label change/restore and post-read token
changes; the ordinary limited caller cannot restore a raised label itself.

## E1-H2 caller binding: authentication id and opener binding implemented (2026-11-06)

Static review and the complete proposed contract are in `E1_H2_CALLER_BINDING.md`.
The authentication id (logon LUID) part was already implemented and committed:
`struct token` carries `auth_id`, `get_token_info` returns it, and
`TokenStatistics` reports the real `AuthenticationId` instead of zero.
That change increased `request_max_size` (`server/protocol.def`,
`include/wine/server_protocol.h`) and `$max_req_size` in `tools/make_requests`
from 64 to 72 bytes and bumped `SERVER_PROTOCOL_VERSION` from 973 to 974.
System tokens use the fixed id 0x3e7, the first interactive token gets a new id,
and the linked full token copies its source's id. The id is propagated through
trusted creation, duplication, filtering, inherited primary tokens and pipe
impersonation. The privileged create-token authentication-id input is honored.
Previously verified for that authentication-id change: full WoW64 build and
`advapi32 security` runs in both architectures, with 10 file/registry ACL
failures per run (lines 4005-4057, 6510, 6522, 6962; no baseline comparison).
Those results do not validate the opener-binding changes below.

E1-H2b now retains the opening `struct process` directly in the client
`pipe_end` at `create_pipe_client`, along with a reference to its primary
token, captured TokenId/ModifiedId and whether the opening thread had a token.
The server end queries this record through its connected client, rather than
looking up a saved PID. Disconnect (including either end's destruction) releases
and clears the process/primary-token references; failed setup uses the same
cleanup, and each replacement client has a fresh record. Cleanup tolerates a
missing pseudo-fd on allocation failure, and client-creation failure returns
NULL without dereferencing it. The existing effective-token pipe impersonation
behavior is preserved. `server/token.c` and `server/security.h` add only a
small token-id accessor; this slice does not change token mutation tracking.

The project-private `get_pipe_caller_binding` request takes a server-end
`pipe` handle with FILE_READ_ATTRIBUTES. It requires the same gate used to
select a usable primary linked token: elevation enforcement, LocalSystem token
role, `sysrun_process_privileged(current->process)` and enabled SeTcbPrivilege
on the process primary token. Otherwise it returns STATUS_ACCESS_DENIED.
Invalid/wrong-type handles, including client ends, return
STATUS_INVALID_PARAMETER_1; missing handle access returns STATUS_ACCESS_DENIED;
an unconnected server end returns STATUS_PIPE_DISCONNECTED. Normal checked
handle allocation returns non-inheritable SYNCHRONIZE |
PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_QUERY_INFORMATION access to the
retained process and TOKEN_QUERY only to the retained primary token. The reply
also includes the opener PID/start_time, captured TokenId/ModifiedId,
`impersonated` and `token_current`. The last flag means the retained token
is still the process's primary-token object and its ModifiedId still matches.
It does not assert liveness or absence of changes that do not update ModifiedId.
Partial handle allocation is unwound before returning an error; reply handles
are published only after both allocations succeed.

`NtQueryWexPipeCallerBinding` is a private ntdll export, implemented on the
PE side in `wine/dlls/ntdll/sec.c` using the existing `wine_server_call`
transport and its WoW64 marshalling. No new syscall/unixlib entry or edit to
`dlls/ntdll/unix/server.c` is needed. Its internal declaration is in
`include/winternl.h`; callers can resolve the export with GetProcAddress:

```c
NTSTATUS WINAPI NtQueryWexPipeCallerBinding(
    HANDLE pipe, HANDLE *process, HANDLE *token, ULONG *pid,
    LARGE_INTEGER *start_time, LUID *token_id, LUID *modified_id,
    BOOL *impersonated, BOOL *token_current);
```

All output pointers are required. On request failure the outputs are zero;
on success the caller must close both returned handles. The flags are reported
for the broker to enforce its policy; an impersonated open or a changed token
does not itself make this query fail. The broker must separately check caller
liveness and the rest of the E1 authorization contract.

Protocol artifacts `server/request_handlers.h`, `server/request_trace.h`
and `include/wine/server_protocol.h` were hand-updated to match
`tools/make_requests` output conventions because the generator could not be
run in this sandbox. `SERVER_PROTOCOL_VERSION` is now 975; the new request
is 16 bytes and its reply is 56 bytes including the header and alignment
padding. PID and start_time both fit; the existing 72-byte maximum is unchanged.
Client/server protocol users must be rebuilt together. No build, generator run
or runtime test was possible for E1-H2b; WoW64 build and focused lifecycle,
access-denial, partial-allocation and token-change fixtures remain unverified.

Historical H2b deferrals (per-message provenance and version tracking are now
implemented by the S3 entry above): per-message writer provenance, including transceive
and the identity of the exact consumed request message. This query establishes
only the opener binding and cannot detect another process or impersonating
thread writing through a transferred handle. It is not the complete section
(c) authorization facility. Server-generation/capability metadata, host-peer
UID validation and broker integration are also outside this slice. Still
needed: successful security-relevant token mutations must consistently update
ModifiedId (integrity-label/default-DACL paths currently do not), with
change-then-restore tests; provision one interactive identity per supported
trusted user/server-session lifetime and separate service identities, reject
older/stub capabilities, and implement trusted host-logon/session mapping
before claiming multi-session support. Existing process-information and
token-session queries need no new implementation.

## dcomp: rectangle-clip and 2D transform animation setters, transform objects (2026-11-05)

`wine/dlls/dcomp/device.c`: implement the remaining animation setters whose
property already exists in our state, and the five 2D transform object classes.

`IDCompositionRectangleClip`: `SetLeft/Top/Right/Bottom` and the eight
`Set*RadiusX/Y` animation setters (previously `E_NOTIMPL`) now accept an
animation when the matching property exists, mirroring the offset-animation
contract: `E_INVALIDARG` for NULL, a not-yet-ended animation, or an animation
from another device; `E_NOTIMPL` for a foreign vtable. The plain float setters
validate finiteness only (`E_INVALIDARG` for NaN/inf), matching Windows, which
accepts out-of-range values. `Commit` samples each animated property once at
the commit reference time through the shared animation sampler.

`IDCompositionTranslateTransform`, `IDCompositionScaleTransform`,
`IDCompositionRotateTransform`, `IDCompositionSkewTransform` and
`IDCompositionMatrixTransform`: new refcounted transform objects. Each stores
its animated properties and exposes the plain float setters plus the matching
`Set*Animation` setters with the same validation rules as the offset
animations. `SetMatrix` validates the six elements for finiteness
(`E_INVALIDARG` for NaN/inf); `SetMatrixElement` validates the row/column
bounds (`E_INVALIDARG` outside row 0..2, column 0..1) and the value for
finiteness. `Create*Transform` on the device, device2, device3 and
desktop-device interfaces now creates the object (`E_INVALIDARG` for a NULL
output pointer). `CreateTransformGroup` and the 3D transform factories remain
`E_NOTIMPL`.

`IDCompositionVisual::SetTransformObject`: stores the transform object pointer
without taking a reference (Windows does not add a reference when a transform
is attached to a visual), clears the plain `SetTransform` matrix (the two are
mutually exclusive), and validates `E_INVALIDARG` for a transform from another
device and `E_NOTIMPL` for a foreign vtable. `Commit` builds the visual's
matrix from the transform object's current (sampled) values using the standard
D2D row-vector affine formulas (translate, scale/rotate/skew about the center,
matrix as-is). The retained-scene renderer uses the resulting matrix unchanged.

`IDCompositionEffectGroup::SetOpacity`: validate finiteness only
(`E_INVALIDARG` for NaN/inf); Windows accepts values outside [0,1].

`wine/dlls/dcomp/tests/dcomp.c`: add `test_clip_animation`,
`test_effect_group_opacity`, `test_transforms` and
`test_visual_SetTransformObject` in the existing style. `dcomp` runs 1112
tests, 0 todo, 0 failures on x86_64 and i386 (up from 1002).

Native behaviour was pinned with MSVC probes on Windows 11 (x86_64 and i386,
identical results): all probed HRESULTs match the implementation, including
`SetOpacity(-1.0)` -> `S_OK`, `SetMatrixElement` out-of-bounds ->
`E_INVALIDARG`, and the no-reference semantics of `SetTransformObject`. The
full test exe cannot run to completion natively because the pre-existing
`test_surface_interface` calls a Wine-only `IDCompositionSurfaceUnknown`
vtable slot that does not exist in the native interface; native verification
is therefore via the probes.

## combase: LocalService name buffer and ServiceParameters (2026-11-05)

`wine/dlls/combase/rpc.c` `create_local_service` read the AppID `LocalService` value into a GUID-sized buffer (39
characters), so service names longer than 38 characters (the Chrome updater's `GoogleUpdaterInternalService157.0.8089.0`)
failed with `ERROR_MORE_DATA` and activation fell through to a `dllhost.exe` surrogate; the buffer now holds a full
service name (256 characters). It also reads the documented `ServiceParameters` value first and keeps `ServiceParams` as
a fallback. Verified in the QEMU guest with the Chrome MSI trace (the service is now started with `--com-service`;
the install still stops later, see `CHROME_INSTALLER_ANALYSIS.md` section 8) and with the ole32 `compobj` test
(1229 tests, 0 failures, both architectures). An earlier opposite-WOW64-view retry was a misdiagnosis and was removed.

Known deviation: the surrogate fallback remains unchanged. Wine still may launch the default `dllhost.exe` when
`DllSurrogate` is absent; the proposed surrogate-semantics fix was deliberately not applied because its Windows
behavior is unverified and the change is risky.

## P13 flat8 opaque accent frame (2026-11-05)

Wine files touched: `wine/include/wine/dwm_protocol.h`, `wine/dlls/dwmapi/dwmapi_main.c`,
`wine/dlls/dwmapi/tests/dwm_attr.c`, `wine/dlls/uxtheme/window.c`, `wine/dlls/win32u/defwnd.c`,
and `wine/dlls/winex11.drv/window.c`.
The bridge/theme integration is in `src/dlls/wexshell/dwm_bridge.c` and `src/dlls/themeui/theme_engine.c`.
Static-only implementation of the default-off `DwmFrameStyle=2` / `FrameStyle=flat8` gate; no build, runtime,
fresh-prefix, X11/Wayland screenshot, or presented-pixel result is claimed.

## dxgi/dwmapi: frame statistics and shared colorization semantics (2026-11-04)

Wine changes: `wine/dlls/dxgi/swapchain.c` implements D3D11 `GetFrameStatistics` from the existing successful-Present
counter and a QPC/display-refresh estimate, returning `DXGI_ERROR_FRAME_STATISTICS_DISJOINT` before the first Present
and for windowed non-flip swapchains; `wine/dlls/dxgi/tests/dxgi.c` adds the focused assertions, based on Wine-Staging
patch `dxgi_getFrameStatistics`. `wine/dlls/dwmapi/dwmapi_main.c` makes `DwmGetColorizationColor` and
`DwmGetColorizationParameters` read the same ARGB registry color and opaque flag, with theme-provided
`[VisualStyles] ColorizationColor` continuing to flow through that registry source. `wine/dlls/dwmapi/tests/dwmapi.c`
extends argument and getter-consistency validation. No Open-Shell code was copied.

## dcomp: IDCompositionAnimation objects and animated offset/opacity properties (2026-11-04)

`wine/dlls/dcomp/device.c`: implement `IDCompositionAnimation` as a refcounted
object holding a validated segment list (cubic polynomial
`c0+c1*t+c2*t^2+c3*t^3`, sinusoidal, repeat and end segments) with the Windows
validation rules: `E_INVALIDARG` for NULL, not-yet-ended, out-of-order
(`beginOffset` earlier than the previous segment's end), negative repeat
duration, repeat before any segment, and NaN/inf arguments; `E_NOTIMPL` for a
foreign vtable; `E_INVALIDARG` for an animation from another device. `End`
before any segment succeeds, matching the staging contract.
`CreateAnimation` on the device, device2, device3 and desktop-device
interfaces now creates the object. `IDCompositionVisual::SetOffsetXAnimation`
and `SetOffsetYAnimation` and `IDCompositionEffectGroup::SetOpacityAnimation`
accept an animation when the matching property exists in our pending/active
state: the setter validates the object, takes a reference and stores it in the
pending state; `Commit` copies it to the active state and samples it once at
the commit's reference time (system time in 100ns units, so elapsed seconds
are measured from the `SetAbsoluteBeginTime` `LARGE_INTEGER`) to fill the
plain float property,
so the existing retained-scene renderer uses it unchanged. There is no
per-frame animation engine: the value is sampled at `Commit` only. Setting the
plain float afterwards replaces the animation, as Windows does. All other
animation setters (transform, rectangle clip, etc.) keep `E_NOTIMPL` where our
state has no such property.

`wine/dlls/dcomp/tests/dcomp.c`: port `test_visual_SetOffsetXAnimation`
(staging patch 0044, `todo_wine` removed since it now passes) and
`test_animation` (Add*/End error codes) with attribution to Zhiyi Zhang.
`dcomp` runs 991 tests, 3 todo, 0 failures on x86_64 and i386.

## dcomp: device and visual conformance contracts (2026-11-04)

`wine/dlls/dcomp/device.c` matches the selected Wine-Staging conformance contracts for device
creation and QI/version gating, NULL-output validation, desktop-HWND target rejection, visual
creation, swapchain/surface content acceptance and reference retention, target-root ownership and
reparent rejection, visual-child ordering/reparent rejection, and enum validation for bitmap
interpolation, border mode and back-face visibility. `SetOffsetX` stores the pending value and
returns `S_OK`. These are HRESULT, QI, ownership and setter-contract changes only; the retained
scene and transaction design is unchanged. The corresponding test provenance is recorded beside
each ported function in `wine/dlls/dcomp/tests/dcomp.c` (staging patches 0002, 0004, 0007, 0009,
0014, 0039, 0045 and 0050). Static inspection only; no runtime result is claimed here.

`wine/dlls/winewayland.drv/wayland_surface.c`: publish `window.scale`, rounded
to thousandths, in the `__wine_wayland_scale` HWND property on surface creation,
role scale initialization and fractional-scale changes; remove it on surface
destruction. Preserve the existing `__wine_wayland_scale_120` property and its
notifications for current shell consumers. The DWM shell bridge uses the new
property to convert thumbnail and effect geometry from Wine pixels to surface
units. No protocol change. Static validation only; user builds and Wayland
runtime checks remain. See `DWM_P5_WAYLAND.md`.

## G4 unbound composition frame retention (2026-10-21)

Wine `4315be8`, `dlls/dxgi/swapchain.c`, `dlls/wined3d/swapchain.c` and
`include/wine/wined3d.h`: capture-only internal Present retains a composition
producer frame submitted before DComp target binding, without drawing it.
Normal command-stream ordering/latency/rotation and retained ownership remain;
later Commit cannot accidentally substitute an unpresented backbuffer. GL/Vulkan
only, same bounded formats/sizes. All29 correctness groups both PEs/backends,
G0-G3, pacing and two real frozen Electron lifecycle runs per backend pass.
Actual settled frames inspected; early resize transients remain negative and
no installed-shell/native-acceleration or G4 merge-ready claim is made. See
CHROMIUM_GRAPHICS_G4_FROZEN_RESIZE_FIXED_20261021.md. Compositor unchanged.

## G4 native empty parent clip (2026-10-21)

Compositor `94faa651`, `src/protocols/wex-window.c`: explicitly disable a render
subtree when its intersection with the parent is empty; wlroots interprets an
empty clip as no clipping. Re-enable on nonempty intersection. Independent
outside-child and parent-shrink leaks reproduced before repair;24 exact native
pixel/geometry/lifetime controls pass after it. WoW64 own/foreign pixels and
real Electron GL/Vulkan live125%→150% lifecycle pass scoped controls. Wine571e907
unchanged. See CHROMIUM_GRAPHICS_G4_NATIVE_GEOMETRY_20261021.md for remaining
installed-theme/native-accelerated/frame-timing gates; no master merge.

## G4 native Chromium cross-process rendering (2026-10-21)

Wine `571e907`, `dlls/winewayland.drv/{wayland.c,wayland_surface.c,wayland_wex.c,
waylanddrv.h,wex-window-v1.xml}` and `dlls/wined3d/swapchain.c`: private v11
cross-connection rendering role for a producer child beneath a foreign UI root,
published parent identity/logical scale, cached attachment geometry and narrow
opaque-cover background-capture elision. Partial/translucent backgrounds are
not substituted. Matching compositor `1b9df94e` on its dedicated
`codex/g4-native-render-bridge` branch adds clipped input-passive render roles
and parent/producer revocation. Source is original, no proprietary payloads.
Both PEs/GL/Vulkan exact own/foreign full-target pixels;16 native lifecycle
controls,28 regression groups both backends/both PEs, G0–G3, pacing and real
Electron/WebView2 controls pass scoped checks. Fractional scale, attachment-role
migration, native accelerated/installed-shell and transient resize-border
checks remain; generic foreign GDI/partial underlay remain unsupported.
Evidence: CHROMIUM_GRAPHICS_G4_NATIVE_BRIDGE_20261021.md. No master merge.

## G4 X11 startup caption clipping (2026-10-21)

Wine `54bc44a`, `dlls/winex11.drv/window.c`: apply legacy window-region origin
adjustment only without client-side graphics. Surface shapes are already in
drawable coordinates; shifting them again clipped real Chromium startup frames.
Both PEs pass default/open Luna and explicit unmanaged Classic caption checks;
all28 correctness groups pass GL/lavapipe. Evidence and remaining desktop gates:
CHROMIUM_GRAPHICS_G4_CAPTION_FIXED_20261021.md.

## G4 R2 event and WoW64 Vulkan allocation ownership (2026-10-21)

Wine `2c1e3ef`, `dlls/d3d11/{device.c,d3d11_private.h}`: pending fence waiters
retain event objects through duplicated handles, close them on all notification/
teardown/rollback paths, and use distinct CS command identity for cancellation.
Native Windows x64/x86 comparison reproduces the lost-event bug in old Wine.
Wine `1dcd479`, `dlls/win32u/vulkan.c`: retain/release Wine-synthesized low-address
host imports on normal/failure paths, without freeing caller-owned host pointers.
Repairs an observed64MiB/device WoW64 Vulkan leak and full-suite address-space
exhaustion. Evidence, limits and open gates: CHROMIUM_GRAPHICS_G4_R2_LIFETIME_20261021.md.

## G4 inherited border modes and coverage (2026-10-21)

Wine `61929ac`, `dlls/{dcomp/device.c,dxgi/swapchain.c,wined3d/swapchain.c}` and
`include/wine/{dcomp_layer.h,wined3d.h}`: validate/retain/inherit border mode,
transactional publication, independent soft-edge reference coverage with hard
default and preserved bitmap interpolation. Scoped evidence and limitations:
CHROMIUM_GRAPHICS_G4_BORDER_VERIFIED_20261021.md. Not exact native-AA certification.

## G4 dirty-flush repaint notifications (scoped verification completed)

Wine `bc7011f`, dlls/win32u/dce.c, dlls/dxgi/{factory.c,swapchain.c,
dxgi_private.h}, include/wine/dcomp_underlay.h: experimental asynchronous
backing-flush notification and retained redraw, with guarded notification-window
lookup/Release and bounded message coalescing. No production timer/poller.
Historical repeated-paint/GetMessage failures are preserved in the resume note;
the timeout was a zero HWND timer-ID/success-value mismatch in the probe. An
explicit identifier and separate watchdog repair the test without changing Wine
or relaxing assertions. All 22 groups now pass both PEs/GL/lavapipe, including
pending-state preservation, real WM_PAINT/observed obscure-expose, idle unchanged
path counters and queued teardown. G0-G3, pacing and real consumer controls pass
scoped checks. No merge: full R1-R4 remain incomplete. Current identities and next
steps: CHROMIUM_GRAPHICS_G4_REPAINT_VERIFIED_20261020.md.

## G4 ordinary GDI underlay retention (2026-10-20, second continuation)

Wine `48000ca`, `dlls/{dcomp/device.c,dxgi/swapchain.c,wined3d/swapchain.c,
wined3d/wined3d_private.h,win32u/dce.c,win32u/window.c,winex11.drv/bitblt.c}` and
private `include/wine/dcomp_underlay.h`: retain the ordinary HWND GDI background
below composition content. Cache a reference-counted DIB with prepared/active
target surfaces, sample the separate GDI backing (never the previous screen
output), and restore it when the last visual detaches without consuming an
already prepared scene or rotating an unpublished producer buffer. Explicitly
deliver that restoration to the application HWND, not the hidden producer.

X11's direct-drawing optimization formerly discarded the GDI backing when a GL
client drawable existed, causing resize feedback. A private HWND-lifetime policy
keeps its normal backing alive and win32u keeps GDI DCs on it; live registrations
remain separately owned/released per top/bottom target layer. Duplicate live
layers return WINDOW_ALREADY_COMPOSED; foreign-process HWNDs are denied. These
properties are coordination, not a security mechanism. No polling is added.

Cost: cached target DIB plus ordinary HWND backing, capture/copy and underlay
upload where needed. A fully covering eligible opaque GL leaf skips the underlay
work; the four old producer counters do not count GDI traffic. Not zero-copy or
a power/performance result. All 21 groups pass both PEs on software GL/lavapipe;
G0-G3, pacing, real WebGL1/2, Electron lifecycle and inspected frozen front-window
controls pass scoped checks. Automatic expose, general DirectX/layered/child
ordering, soft AA, R2/R3 and actual Classic/Luna/Wayland/physical hardware remain
open. See CHROMIUM_GRAPHICS_G4_BACKGROUND_20261020.md for negative controls and
failed intermediate approaches; no master merge approval.

## G4 unrestricted dirty-list assembly (2026-10-20, resumed)

Wine `273cacd`, `dlls/dxgi/swapchain.c`: supersedes the initial 64-rectangle
complement-slicing implementation below. Assemble pending history in order:
copy the coherent previous frame, apply clipped scroll, overlay every dirty
rectangle from the producer, then copy the completed image to the producer's
presentation buffer. Dirty writes therefore win without interval sorting,
quadratic complement fragmentation, fixed arrays or an arbitrary count cap.
All metadata is validated before enqueueing blits. No caller pointer survives
the call. Full Presents still require only the history snapshot copy.

Partial-frame cost is two full-frame GPU copies plus the scroll and dirty
regions; two history allocations remain. This is not zero-copy or a measured
performance win. The real 65-rectangle negative control fails on both PEs
before this change; all 19 required correctness groups then pass on software
GL/lavapipe for both PEs. Real WebView2 WebGL1/2 pixels and Electron input/window
lifecycle remain passing. Baseline startup flakiness and inherited upstream
failures remain recorded in the continuation report; no merge approval.

## G4 transactional bitmap interpolation (2026-10-20, resumed)

`dlls/dcomp/device.c`, `dlls/dxgi/swapchain.c`, `dlls/wined3d/swapchain.c`,
`include/wine/{dcomp_layer.h,wined3d.h,winedxgi.idl}`: validate NEAREST/LINEAR/
INHERIT, retain pending/active interpolation and resolve inheritance at Commit.
Keep the documented root default nearest-neighbor. Reference composition now
supports texel-center bilinear interpolation with clamped taps and premultiplied
channels; integer-aligned unit-scale opaque GL scenes retain their existing
GPU route because both filters sample identical texel centers there. Scaling,
fractional transforms and alpha still use the labeled CPU reference fallback.

The private scene layout changes, so its builtin binding IID is now
`bc193c8b-df4f-4c75-8a59-0ab8ffccdc0b`; matched builtin DLLs required. No DXVK
interop, linear-light blending, soft-border antialiasing or acceleration claim.
Both PEs fail the new exact quarter-texel pixel test before the fix; afterward
all 18 correctness groups pass on software GL/lavapipe, including inheritance,
override/reset, pending edits, retained property-only Commit, both-axis sampling,
edge clamping and premultiplied alpha. Real Electron lifecycle remains passing.

## G4 coherent Present1 damage preservation (2026-10-20, resumed)

`dlls/dxgi/{swapchain.c,dxgi_private.h}`: retain two private GPU history
textures for single-sampled sequential / flip-sequential D3D11 swapchains.
Reconstruct pixels outside the caller's dirty rectangles from the last
successfully presented coherent frame, then apply scroll from that immutable
history, excluding dirty pixels. Record full Presents too. Serialize Present
and ResizeBuffers per swapchain; successful resize invalidates history and
final release frees it before the owning device/swapchain. Invalid metadata,
TEST, minimized/unbound presentation and failed Presents do not advance history.
Scroll is flip-sequential only, destination-bounded, clipped using 64-bit math.

This uses existing ordered GPU blits, not CPU image readback or a new per-frame
completion wait. Cost is two additional full-size GPU images and a snapshot
copy per eligible Present, plus reconstruction blits on partial updates; it is
not a zero-copy or power/performance claim. More than 64 dirty rectangles is
explicitly E_NOTIMPL, not silently ignored. Unsupported multisampled / discard
dirty presentation is rejected. D3D12/native DXVK are not changed.

The original two-architecture negative control presents BLUE, RED, then only a
GREEN dirty patch: pixels outside it incorrectly return to BLUE. The repair
preserves RED and survives retained visual movement, subsequent damage,
overlapping dirty rectangles, scroll overlap/priority, invalid metadata, TEST
and extreme offsets. Real WebView2 and Electron front-window controls no longer
show the observed stale trails/background patches. These are isolated Xvfb
software-driver controls, not full G4 or shell/theme acceptance.

## G4 available multisample render targets (2026-10-20, resumed)

`dlls/d3d11/device.c`: report MULTISAMPLE_RENDERTARGET when a renderable format
has an actually supported sample count, independently of the previous combined
4x-and-8x resolve/load check. Keep exact per-count quality queries unchanged and
do not expand resolve/load flags just because a render target exists. Add a
TRACE of returned format flags for reproducible capability diagnosis.

The owned Mesa software drivers support 4x RGBA/BGRA but not 2x/8x. Previously
the bit was absent; ANGLE's checked multisample table became empty and Skia
rejected ordinary framebuffer formats. Both architectures' negative controls
fail before the fix; all 16 custom groups pass afterward on GL and lavapipe,
including real 4x RTV clear/resolve/staging pixels and unsupported-count checks.
The unchanged WebView2 host now progresses without its prior GPU/Skia fatal
errors, and an opt-in WebGL1/2 diagnostic reads correct red default/FBO pixels.
Actual front-window output still shows moving-content trails; no G4 acceptance,
performance, physical GPU or feature-level-conformance claim is made.

## G4 honest newer video-interface exposure (2026-10-20)

`dlls/d3d11/device.c`: do not advertise ID3D11VideoDevice1 while the matching
VideoContext1 is absent and VideoDevice1-only entry points are unimplemented.
The base ID3D11VideoDevice remains available. This repairs a real Chromium
startup invariant, not video decoding/HDR support. A before/after regression
fails on both architectures before the change and passes afterward; all 15
custom correctness groups pass on both software GL/Vulkan architectures.
The default WebView2 run gets past its initial video-interface CHECK and
reaches a different Skia backend-format fatal error. G4 is still incomplete;
no consumer acceptance or security/sandbox enforcement is inferred.

## G4 opaque retained OpenGL delivery (2026-10-20)

`dlls/wined3d/{swapchain.c,wined3d_private.h,wined3d.spec}`,
`include/wine/wined3d.h`, `dlls/dxgi/swapchain.c`: retain the last presented
opaque BGRA/RGBA image in an independently owned GPU texture. Ordinary frames
copy in the ordered command stream; only allocation/resize drains it. Eligible
non-layered HWND scenes (unit opacity, no clips, integer translation, unit scale)
blit retained producers back-to-front into the real window drawable. Capability
gates require an FBO-attachable source and glBlitFramebuffer. No Vulkan dependency
or new per-frame CPU readback/completion loop is introduced for this route.

Other scenes still use the explicit CPU reference renderer. Entering that path
lazily reads the last PRESENTED GPU snapshot, never an unpresented producer
buffer; returning from a newly presented CPU frame preserves it until the next
GPU capture. A private diagnostic GetPrivateData GUID exposes capture/readback/
composition counts, not public frame/scanout statistics. Both architectures pass
14 correctness groups on llvmpipe GL and lavapipe fallback, G0-G3 regressions and
five pacing controls. This is not zero-copy, accelerated cross-process sharing,
physical GPU proof, full alpha/clip GPU rendering or browser certification.

## G4 multi-target preparation and safe reparenting (2026-10-20)

`dlls/dcomp/device.c`: prepare independent target snapshots before changing any
active visual; deduplicate producers within a target and reject unsupported
cross-target producer routing, duplicate-HWND targets and repeated rooted visual
identity before publication. Scenes may use distinct D3D devices, but a single
scene still cannot mix devices. Bounds remain 128 visuals / 32 content entries
and at most 32 rooted targets per device. Old active nodes are retained while
ALL old child edges are removed, then the new graph is built. This prevents a
reparented child's new sibling links from corrupting its old parent's traversal.
Eleven groups PASS for both software-GL architectures: multi-target pending vs
active pixels, second-target allocation failure rollback, unsupported routing
failure isolation, target detach, reparented pixels and final COM edge release.
This does not claim simultaneous physical scanout or recovery from a backend/
window/device failure during final publication.

## G4 device lifetime and pending-state synchronization (2026-10-20)

`dlls/dcomp/device.c`: visuals, targets, clips and effect groups retain their
creating device. Target/visual teardown and pending setters share the device's
recursive critical section with Commit; live clip/opacity setters use that same
lock. Cross-device clips/effects reject before changing pending state. NULL
transform-object assignment now resets an earlier matrix; non-NULL unsupported
transform objects/parents no longer return a successful no-op. Nine regression
groups pass on both software-GL PE architectures, including concurrent setters,
Commit and Present, followed by releasing the caller's device before children.
This bounded stress test is not exhaustive fault-injection/lifetime proof.

## G4 hierarchical reference composition (2026-10-20)

`dlls/dcomp/device.c`, `dlls/dxgi/swapchain.c`, `dlls/wined3d/swapchain.c`,
and `include/wine/{dcomp_layer.h,wined3d.h,winedxgi.idl}` now retain contentless
visuals as bounded preorder scene nodes (128 visuals, still 32 content entries).
Each node carries its own transformed clip and opacity mode. The CPU reference
renderer isolates LAYER subtrees per pixel and propagates MULTIPLY opacity,
instead of flattening both into leaf opacity. Ancestor clips mask descendants
in the ancestor's coordinates. Scene intervals are validated before publication;
the builtin private binding IID is versioned for the changed scene layout.
New rectangle clips start unbounded, as required by the public API contract.

Both architectures pass eight target-pixel/observer groups on software OpenGL,
including rotated nested clips, all four independent rounded corners, live
clip/effect mutation at Commit, and LAYER-versus-MULTIPLY overlap colors.
This extends the earlier reference slice; it does not establish efficient GPU
delivery, arbitrary HWND background preservation, multi-target routing, real
consumers, hardware or desktop/theme acceptance. G4 remains in progress.

## G4 R1 retained-reference repair (2026-10-20)

`dlls/dcomp/device.c`, `dlls/dxgi/{factory.c,swapchain.c,dxgi_private.h}`,
`dlls/wined3d/{swapchain.c,wined3d_private.h,wined3d.spec}`, and
`include/wine/{dcomp_layer.h,wined3d.h,winedxgi.idl}`: preserve Gemini's unfinished
retained renderer, then repair frame ownership and real delivery. Each producer
retains a reference-counted copy of its last PRESENTED frame, not another
producer's mutable rotating back buffer or an unowned swapchain pointer. Scene
preparation allocates before active-state application; shared content is bound
once. Commit repaints retained frames without consuming a producer back buffer.
Target release revokes bindings; resize reallocates bounded reference surfaces.

Composition preserves BGRA/RGBA and premultiplied-versus-ignored alpha metadata.
CPU reference blending feeds Wine's real GL back drawable or Vulkan presentation
image; scratch textures never impersonate a window drawable. Vulkan recreates a
resized target before blitting instead of scaling into its stale extent. Leaf
fractional/rounded masks and bounded affine transforms are retained at Commit.
Preflight rejects ancestor clips, isolated non-unity LAYER groups, cross-device
scenes and multiple rooted targets rather than accepting incorrect rendering.
The extended private COM binding has a new IID; matched builtin DLLs are required.

This is CPU readback/reference composition, NOT zero-copy/GPU composition,
arbitrary application-background transparency, full R1/G4 acceptance, native DXVK
interop or Chromium certification. Nearest/binary sampling and remaining gates
are documented in CHROMIUM_GRAPHICS_G4_R1_REPAIR_REVIEW.md. Classic/Open Luna and
real X11/Wayland/hardware regressions are not inferred from unchanged theme code.

## G4 independent correctness boundary (2026-10-19)

Wine f3ecadd3 on codex/g4-correctness repairs shared fence notifications in
d3d11/device.c and d3d11_private.h; direct builtin composition binding in
wine/winedxgi.idl, dxgi/{swapchain.c,factory.c,dxgi_private.h} and dcomp/device.c;
and composition-only opaque drawable clears in wined3d/swapchain.c and
wine/wined3d.h. Unsupported properties/multiple content leaves reject honestly.
This is not a complete retained compositor, browser, hardware or desktop pass.
See CHROMIUM_GRAPHICS_G4_REPAIR_REVIEW.md and the G4 completion work order.

## G3 independent correctness repair (2026-10-18)

On `codex/g3-correctness`, D3D11 CopyResource checks resource dimensions before
the inherited shared-Texture2D hook; ordinary buffer/1D/3D copies retain the
normal WineD3D path.
DXGI initialization likewise queries only the matching resource type while its
outer D3D object is under construction, avoiding NULL-inner forwarding crashes.
Fence Wait/Signal use a new ordered WineD3D CS packet, with an event-based CS
wait and backend completion before publishing a signal.
OpenGL finishes all device contexts; Vulkan submits and waits its graphics
queue; no-3D has no GPU work. Public/private fence refs retain queued objects
without destroying the device on its own CS thread. This conservative barrier
is not a zero-copy or performance claim. No-CS-thread mode returns E_NOTIMPL
rather than pretending to implement nonblocking queued waits. See
`CHROMIUM_GRAPHICS_G3_REPAIR_REVIEW.md` for verification and remaining gates.

## G4 DirectComposition, Retained Visual Tree, and Pacing (2026-10-18)

On `gemini/chromium-graphics-g4`:
- `dlls/dcomp/device.c`: Implemented retained visual tree operations (`AddVisual`, `RemoveVisual`, `RemoveAllVisuals`, reparenting with cycle rejection and pre-detach reference visual validation), visual properties (`SetOffsetX`, `SetOffsetY`, `SetTransform` with affine 2D scale/translation, `SetClip`, `SetContent`, `SetEffect`, `SetOpacityMode`), `IDCompositionEffectGroup` (`SetOpacity`), and `IDCompositionRectangleClip` (radii and bounds). Evaluates clip and effect objects dynamically on `Commit()`, unbinds detached visuals from their target HWNDs, and utilizes cross-thread safe parameter posting (`WINE_DCOMP_SET_TARGET_PARAMS_OWNED`).
- `include/wine/dcomp_layer.h` & `dlls/dxgi/factory.c`: Defined explicit `WM_WINE_DCOMP_SET_TARGET` modes (`LEGACY`, `PARAMS`, `PARAMS_OWNED`). `dcomp_layer_compute_placement` proportionally calculates source and destination rectangles for clipped composition visuals, preventing squashing while tracking `fully_clipped`. Frees thread-posted parameter blocks safely.
- `dlls/dxgi/swapchain.c` & `dlls/dxgi/dxgi_private.h`: Synchronized composition placement parameters (`target_hwnd`, `dst_rect`, `src_rect`, `fully_clipped`) under `wined3d_mutex` and passed to `wined3d_swapchain_present`. Removed artificial backbuffer index rotation so `IDXGISwapChain3::GetCurrentBackBufferIndex()` consistently returns 0 matching the actual presented buffer in WineD3D flip model. Mapped `WINED3DERR_INVALIDCALL` to `DXGI_ERROR_INVALID_CALL` in `SetMaximumFrameLatency` and `GetMaximumFrameLatency`. Implemented window occlusion detection checking `swapchain->target_hwnd` for minimized state (`IsIconic`), returning `DXGI_STATUS_OCCLUDED` for proper application frame pacing. Added `IDXGISwapChain3::ResizeBuffers1` forwarding.
- Verified on Debian WoW64 under isolated Xvfb + llvmpipe: 11/11 G3 entry gate tests PASS, 6/6 G4A composition probe tests PASS, 5/5 G4B presentation and pacing tests PASS on both `x86_64` and `i686`. See `docs/CHROMIUM_GRAPHICS_G4_ACCEPTANCE.md`.

## Independent token-security correctness repair (2026-10-18)

`codex/token-security-correctness` retains deny-only groups in the deny-ACE
matching path even when ENABLED is clear, while excluding them from allow ACEs.
Shell elevation preserves helper cancellation versus actual startup/unsupported/
timeout errors and never returns a target handle on helper rejection. Duplicate
fork `programs/consent` sources were removed (recoverable in Git); the owned
`src/programs/consent` module is the single assembly source. It has no shipping
fixture/direct-password-helper bypass and fails unsupported credential requests
closed. This is functional repair, not complete host authorization/containment.
See TOKEN_SECURITY_REPAIR_REVIEW.md and the checkpoint-B work order.

## Checkpoint B: elevation helper audit and token restriction (2026-10-22, corrected)

- `server/token.c`:
  - Added an explicit `is_restricted` flag in `struct token`.
  - Replaced the synthetic Null SID (`S-1-0-0`) inserted for a disjoint restriction with an empty restricting
    set that stays restricted, so every access check is denied.
  - `filter_token` fails with `STATUS_NO_MEMORY` when allocating a restricting SID fails, without publishing
    a partial token.
- `dlls/shell32/shlexec.c`:
  - Three-state helper status: unset (key or value absent, or an empty string), configured, invalid (wrong
    type, odd or oversized data, whitespace, control characters, read error). Invalid fails closed with the
    exact error and no process handle.
  - With the helper unset, `ERROR_ELEVATION_REQUIRED` from `CreateProcess` returns `ERROR_BAD_FORMAT` as before.
- `dlls/kernelbase/process.c`: `is_elevation_required` reads the helper first. Unset returns before the
  manifest is parsed; anything else falls through to the manifest check.
- `dlls/ntdll/loader.c`: `is_elevation_helper_unset` replaces the boolean check; only an unset helper lets the
  loader elevate silently.
- `programs/conhost/window.c`: `update_window` skips the maximum window size computation when the console
  font cell size is zero (no usable console font), which raised an unhandled division by zero.
- `programs/explorer/systray.c`: no change. The checkpoint B edits were reverted.
- `dlls/advapi32/tests/security.c`: `test_restricted_sid_intersection` expects 0 restricting SIDs for a
  disjoint intersection.


## Elevation boundary, plan steps 2 and 3 (2026-10-22)

Everything below applies only while `HKLM\Software\Wine\Elevation\Helper` (64-bit view) is configured, using
the same unset rule as the ntdll loader. With the helper unset nothing changes. Native values come from
`TOKEN_SECURITY_REFERENCES.md`.

- `server/registry.c`: `elevation_helper_unset()` reads the helper from the in-memory registry;
  `object_is_registry_key()`.
- `server/security.h`: `elevation_enforced()` and the declarations below.
- `server/token.c`:
  - tokens carry a `lineage_id` shared by a token and its duplicates and filtered copies;
  - `token_check_assign_primary()`: a non-primary token below `SecurityImpersonation` is refused
    (`STATUS_BAD_IMPERSONATION_LEVEL`); a token outside the caller's lineage needs an enabled
    `SeAssignPrimaryTokenPrivilege` or `SeTcbPrivilege` (`STATUS_PRIVILEGE_NOT_HELD`), re-implementing ReactOS's
    child/sibling rule;
  - `token_duplicate` will not raise an identification-level token to a primary token;
  - `check_object_access` fails every open made while impersonating an identification-level token
    (`STATUS_BAD_IMPERSONATION_LEVEL`, a registry key `STATUS_ACCESS_DENIED`).
- `server/process.c`: `new_process` and `set_process_info(SET_PROCESS_INFO_TOKEN)` call
  `token_check_assign_primary()`; `grant_process_admin_token` needs an enabled `SeTcbPrivilege`.
- `dlls/advapi32/security.c`: `CreateProcessWithTokenW` needs `SeImpersonatePrivilege`
  (`ERROR_PRIVILEGE_NOT_HELD`).
- `dlls/shell32/shlexec.c`, `dlls/kernelbase/process.c`, `dlls/ntdll/loader.c`: read the helper from the 64-bit
  registry view, as the server does. 32-bit processes previously read `Wow6432Node`.
- `dlls/advapi32/tests/security.c`, `dlls/shell32/tests/shlexec.c`: conformance tests for the above, and the
  approved-helper cases now expect `ERROR_BAD_IMPERSONATION_LEVEL` until the elevation broker exists.

## Elevation boundary, plan step 2b: the limited token (2026-10-22)

Wine commits `4fced06b`, `839c0f31`, `4fa6f4ac` (hashes of the working branch; the pushed ones differ).

- `server/token.c`, `server/security.h`: the `LUA_TOKEN` and `DISABLE_MAX_PRIVILEGE` bodies of
  `DECL_HANDLER(filter_token)` moved into `token_apply_filter()`; `filter_token` behaves as before.
  `token_make_filtered()` applies the filtering to the root token. No behaviour change on its own.
- `server/process.c`: while a helper is configured, the root token (the one every process inherits) goes through
  `token_make_filtered()`: Administrators deny-only, `SeChangeNotifyPrivilege` only, Medium integrity, elevation
  Limited. Helper unset: unchanged. The registry is loaded in `init_registry()` before the first client can
  connect, so the setting is known when the first process is created.
- `server/token.c` (`token_make_filtered`): the filtered root token keeps the native filtered-admin privilege set that
  Wine defines (D1): `SeChangeNotifyPrivilege` enabled, `SeShutdownPrivilege` and `SeUndockPrivilege` disabled.
  `filter_token` with `DISABLE_MAX_PRIVILEGE` still keeps only `SeChangeNotifyPrivilege`, as on Windows.
- `server/token.c` (`create_linked_token`): the linked (full) token is the same token, but its handle is now granted
  with the access the caller's integrity level allows (`check_object_access` with `MAXIMUM_ALLOWED`) instead of an
  unconditional `TOKEN_ALL_ACCESS`. A Medium caller otherwise cannot get a handle to a High-labelled token (error 5).
  For a High caller the granted mask is the same as before.
- `server/registry.c` (`key_get_sd`): the default key descriptor now has two variants. Keys under `\Registry\User`
  grant the user, SYSTEM and Administrators full control; other keys grant Users read on the key itself, SYSTEM and
  Administrators full control, and keep the old inherit-only Users ACE last (`advapi32` test `test_GetNamedSecurityInfoA`
  inspects the last Users ACE). Unconditional. **Note:** `check_object_access` treats a key with no explicit
  descriptor as unprotected, and `key_get_sd` is only used when a descriptor is queried, so this change alters
  what `GetSecurityInfo` returns, not what a limited process may do. See the step 2b work order, "Results".

## Elevation boundary: registry and service manager access checks (2026-10-22)

Applies only while `HKLM\Software\Wine\Elevation\Helper` is configured (`elevation_enforced()`), except where
marked unconditional. Work order: `ELEVATION_REGISTRY_ENFORCEMENT_WORKORDER.md`. Wine commits (working branch
`ccr-work`): `91b53ca8`, `c28aafba`, `437525d3`, `2487739e`, `9bb835d1`, `a252e52b`, `d668329f`.

- `dlls/win32u/sysparams.c` (`reg_empty_key`): stops at the first failed delete instead of enumerating index 0
  forever. **Unconditional**.
- `server/token.c` (`check_object_access`): a registry key without an explicit descriptor is checked against its
  default one (`key_get_sd`) instead of being granted.
- `server/registry.c`:
  - `create_key` checks `KEY_CREATE_SUB_KEY` on the parent before it creates a new key (a lookup of the parent
    first, so a denied create leaves no key behind). The handle of a new key is still granted without a check;
    opening an existing key already checked the requested access.
  - **Deviation, accepted by the user (work order item 2):** the keys of the display device cache default to
    Users full control (`display_cache_paths`, `key_in_display_cache`): `Enum\DISPLAY`, `Enum\PCI`, the display
    and monitor `Control\Class` GUID keys, `Control\Video`, `Control\DeviceClasses`, `Hardware Profiles\Current`,
    `HARDWARE\DEVICEMAP`, `Software\Microsoft\DirectX`, with their subkeys. win32u's `prepare_devices` rewrites
    them in every GUI process, where Windows has SYSTEM components do it. A new key above one of them (for example
    `HARDWARE\DEVICEMAP`) may be created too. Effect: a limited process can change the cached display configuration.
  - **Deviation, accepted by the user, temporary:** `Control\ServiceCurrent` (the control pipe number services.exe
    writes for each service process it starts) and `Control\ComputerName\ActiveComputerName` (written by
    `wineboot --init`) are in the same table. Both writers run on the limited token until they get the system
    role; that step removes the two entries (`shortcut:` comment in `server/registry.c`).
- `server/named_pipe.c`: the client end of a named pipe records the token of the thread that opened it, and
  `FSCTL_PIPE_IMPERSONATE` impersonates a copy of that token (stock Wine impersonates the caller itself, with a
  FIXME). Needed so a service can check the access its client really has.
- `programs/services/rpc.c`: `OpenSCManager`, `OpenService` and `CreateService` check the requested access against
  the documented default descriptors of the service control manager and of a service, with the RPC client's token
  (`check_client_access`). The checks are skipped while no helper is configured.
  The default service descriptor gives LocalSystem Wine's `SERVICE_SET_STATUS` (0x8000) too: plugplay in
  `winedevice.exe` (SYSTEM) opens the driver service of `ZwLoadDriver` (for example `winehid`) with it, and no process
  record of `services.exe` names that process for a driver, so the own-process rule did not apply and the load failed.
- `server/named_pipe.c`, `server/token.c` (`token_impersonation_level`): the level a pipe server gets is capped like
  Windows' SeTokenCanImpersonate. Without `SeImpersonatePrivilege` in the server's process token it is
  identification, unless the client has the server's user, is not more trusted (integrity) and is not elevated
  while the server is not. The client's requested SQOS level is not sent to the server (`shortcut:` comment), so
  the cap is the client token's own level. `open_token` with `OPEN_TOKEN_AS_SELF` checks access against the
  process token, so an identification-level caller can still read its client's identity.
- `programs/services/rpc.c`, `dlls/rpcrt4/rpc_transport.c`, `dlls/sechost/service.c`: `OpenService` also grants
  the process the SCM started for a service the rights it uses to report status
  (`SERVICE_SET_STATUS`, query, `READ_CONTROL`), found by comparing `I_RpcBindingInqLocalClientPID` with the
  recorded process id. rpcrt4 implements that call for `ncacn_np` (stock has it for `ncalrpc` only; the matching
  check in `dlls/rpcrt4/tests/server.c` is `todo_wine_if` for named pipes). sechost opens
  the second handle of its own service with `SERVICE_QUERY_STATUS|SERVICE_QUERY_CONFIG` instead of
  `GENERIC_READ|GENERIC_WRITE`. `RpcSs` is openable for start and status by anyone, because Wine starts it on demand
  (`shortcut:` comment).
- Callers that asked for `KEY_ALL_ACCESS` on `HKLM` only to read: `dlls/ntdll/version.c` (Windows version values,
  `KEY_READ`), `dlls/kernelbase/locale.c` (NLS and time zone keys, `KEY_READ`).
- `dlls/shell32/shellpath.c` (`_SHOpenProfilesKey`): when the create with `KEY_ALL_ACCESS` is denied, opens
  `ProfileList` for `KEY_READ`, so shell folders resolve for a limited token.
- `programs/explorer/desktop.c`: the display driver key is created with `MAXIMUM_ALLOWED`; creating a missing
  parent chain opens the existing parents with the requested access, which `KEY_SET_VALUE` is not on `System`.

OOBE final-correctness repairs (2026-10-19) change owned backend/test code only.
The regedit fallback selects existing matching-architecture installed Wine PEs;
it does not replace stock DLLs or alter the Wine gitlink. See
`OOBE_COMPONENTS_FINAL_CHECKS_REPORT.md` for scope and remaining acceptance gates.

Anything under `wine/` that is not new project code, and what we changed. Keep this list short: every entry makes
rebasing on upstream Wine harder. Refactor baseline = the real `wine-11.19` tag
(`455e3509b98a6919fd4ad1def4803e08c41c03b2`); see `REFACTOR_MAP.md` for the audit.
Commit `40c17e1` is the imperfect upstream import, which also includes post-tag upstream changes.

P4 established Wine as a gitlink to d0a0af0681 on wineexplorer/11.19.
Current pin is ed5fe96, integrating the L2 topic through the real-program
checkpoint in WAYLAND_SESSION.md, visual-style support, prefix-split S2/S3
and the independent Fluent-theme changes. The native tray bridge is owned
wexhost/wexshell code and adds no stock-Wine patch.
Fork-only ed5fe96 keeps hosted groups active through logical client-rectangle
changes and orders the layout request before frame commits. Layout replies
do not replay first-adoption activation. The private protocol wire format is
unchanged. Together with compositor acc46fe6 and the owned shell's stale-scale
observation change, maximized foot passes 100%→150%→100%: hosting,
focus/input, client alignment, work area and taskbar. Restored-window scaling
remains intermittent and open; the initial passing run is not a complete
fix. Two follow-up owned-shell trials were unsuccessful and removed. Both
Wine architectures build; fresh-ISO installs, application and tray checks
pass with the restored-scale failure recorded in WAYLAND_SESSION.md.
The polish topic `upstream/win32u-surface-shape` (bcf842a) fixes win32u's
single-byte surface-shape spans: intersect the left mask with the complement
of the right mask, matching the multi-byte path. This fixes volumeicon
Preferences' missing side borders under Wayland. The full 32/64-bit build and
real-program frame matrix at 100%/150% pass. It is also on wineexplorer/11.19.
The earlier "topic, not production" descriptions below are historical: those
commits are now included. Fresh ISO installation acceptance passed: default-X11
Alice login, selected-Wayland Bob login, 32/64-bit applications, real native
applications and the prefix-split assertions (see WAYLAND_SESSION.md).
See WAYLAND_L1.md;
X11 remains the default.
The final C/D same-ISO regression also passes at b1d3ab0 in fresh default-X11
and selected-Wayland installations, including tray and X11 effects/dialog
checks. See WAYLAND_SESSION.md review point 2 for exact image and evidence.
Wine topic 0f25ee1 fixes the existing shell-view default icon spacing call on
64-bit Wine: MAKELPARAM(-1,-1) zero-extends to 0xffffffff, so comctl32 treats
it as literal 65535x65535 spacing. Passing (LPARAM)-1 restores the intended
default. The actual installed Wayland Control Panel's 13 entries now draw;
both architectures build.
The L2 topic c49ebd8 keeps pointer motion outside the old surface bounds during
explicit private compositor capture. A real foot window on the installed
Wayland session could otherwise never grow past its original right/bottom edge.
Ordinary uncaptured motion retains Wine's rounding clamp. Physical QEMU edge
grow/shrink, corner grow and subsequent typing pass. This is still on the L2
topic, not the production pin; see WAYLAND_SESSION.md for the active work order.
Topic 6b3435c coordinates real foot work-area maximize/restore using private
scalar capture and maximize requests in the existing Wayland driver path.
Topic cc59531 draws caption buttons within Wine's metric hit slots: real foot's
drawn maximize glyph previously hit HTMINBUTTON. Topic ac2cc1e restores held
modifiers from wl_keyboard.enter before native xterm's Alt+Tab reaches Wine,
and keeps private-shell topmost overlays independent so Explorer's switcher
is not clipped into the hosted client hole. No driver ABI hook or protocol
version was added. These remain topic commits, not the production Wine pin.
Topic 4fb0940 publishes the existing preferred wl_surface scale as a private
scalar property with an owning-thread notification, so native inventory's
logical rectangles can be reconciled into Wine pixels. It refreshes zone
placement and reserved edges at a scale change. Actual foot resize,
maximize/restore and typing at 150% pass; live maximized scale change remains
unresolved. The owning bridge uses the same scale conversion as the driver.
Topic 055abb3 reuses the existing transparent dummy-content helper when an
all-client hosted CSD proxy changes size without GDI damage. Actual gedit at
150% otherwise loses its taskbar item after startup work-area clamping;
typing and taskbar minimize/restore pass with the fix. Visible SSD pixels and
minimized proxy geometry do not use this path.
The 6b3435c requests preserve the compositor's physical focus/capture checks. Controlled
hosted views acknowledge xdg state without allowing an obsolete
NOSENDCHANGING configure size to overwrite the native-ready frame, and flush
pending frame content after acknowledgement. No generic Wine hook or private
protocol version was added. Exact work-area maximize, taskbar minimize/restore,
menu Restore, and post-restore typing pass on the installed test overlay at 100%.
The L2 topic's cf365e5 binds private protocol v10 and adds a scalar resize
request/commit/cancel transport. Each compositor transition is queued separately
and delivered on the HWND's owning UI thread with a scoped property snapshot;
no Unix pointer enters WoW64 PE and no application call holds win_data_mutex.
Surface generations protect destruction/replacement during reentrant delivery.
Accepted transactions preserve hosting while the frame catches up; only matching
serial completion updates the accepted client hole. Protocol availability is
distinct from native-client eligibility and from enabled sizing controls.
This is fork-only and does not add a driver ABI hook or enable interactive
resize/maximize. See WAYLAND_L2_RESIZE_REVIEW.md for the next boundary review.
The subsequent owned wexhost WH_MSGFILTER handles pending transaction dispatch
and terminal-input deferral without another stock Wine change. The unhosted
64/32 keyboard-loop baseline reproduces production 71572805's first-timer exit;
existing L2 topic commits 445b580 and 903ac75 already fix the generic pre-press /
capture-cancellation loop behavior. Post-release pending publication is handled
in the owned hook, not by adding private shell checks to generic win32u.
Wine topic 07eb6e0 adds a private RESIZE_ENABLE lab property and routes SC_SIZE
to the Win32 sizing loop only for an explicitly opted-in v10 hosted frame.
Stock/old peers and ordinary Wine windows retain their existing xdg handling.
The owned wexhost controller records desired rectangles separately, applies
native-ready frames and publishes only after terminal input. Production controls
do not set this property; live drag previews, DPI and broader-client acceptance
remain pending. No generic win32u hook or new cross-architecture ABI was added.
The next topic commit a061cea queries SPI_GETDRAGFULLWINDOWS for top-level
size/move loops as it already did for child windows, instead of forcing live
dragging. It introduces no private-property check or driver hook in win32u.
The owned controller now publishes matching live previews, retains loop-original
Escape geometry, quarantines FAILED hosting and latches constrained final
geometry in drag-off mode. All of this remains opt-in; DPI and remaining
cancellation/regression acceptance are required before enabling controls.
Compositor 8cb6e315 adds only delayed/ignored/client-selected test publishers;
the compositor runtime is unchanged at e8e5a083.
Wine 7efbcbb subsequently aligns event client rectangles to the existing
surface-local frame grid when absolute rounding would produce a different hole
or origin. It keeps the usual physical rectangle when that maps exactly.
Compositor bea783b6 allows a one-logical-pixel outer-border quantization at
fractional scales only, while keeping native/client-hole dimensions exact,
requiring the hole inside the frame and preserving strict integer-scale
extents. It also reasserts retained pixels' visible primary output before frame
callbacks. No request, ABI or protocol version was added. Actual small-step foot
acknowledgement-only buffer reuse remains an acceptance blocker; review it before
changing readiness semantics or exposing controls. See WAYLAND_L2_RESIZE_REVIEW.md.
Project CPLs/programs, wexhost and theme definitions live under src.

The L2 topic merged production d92d7e4 in 0607ece without changing the shared
registry implementation. Compositor eca5e619's rollback fix preserves the
forward content-response requirement: only an acknowledged rollback surface
commit may confirm the identical retained original buffer at its original
dimensions. Bare acknowledgements, unacknowledged commits and different buffers
cannot use this exception. This restores safe cancellation for foot's unchanged
buffer responses; it does not declare them successful forward resizes or enable
production controls. See the 2026-10-16 section in WAYLAND_L2_RESIZE_REVIEW.md.
L2 opt-in topic codex/wayland-l2 (07eb6e0, including merge 2c3be3b of production
859a1b9, not the production pin) extends the
private protocol through v10, starting with v4 native/controller atom properties and an
asynchronous reservation status. winewayland serializes requests and maps owned
native proxy HWNDs as independent toplevels while keeping ordinary owned-window
behavior. The standard wlr XML is vendored only to satisfy private protocol
interface definitions, with its original notice. Reservation leaves native
composition/focus unchanged. Explicit HOST opt-in now uses v7 numbered group
configuration and focus acknowledgements, preserving logical foreground during
native input and guarded temporary frame focus. Client size changes detach
before retry; callers must exclude the client area from Win32 hit testing.
Private hosting changes are fork-only. Compositor topic d859bdf1 provides v5 active scene grouping
with frame-ring render/input exclusion and disconnect recovery, plus v6 observed
physical focus acknowledgements and guarded frame/native restoration, plus v7
numbered configuration and native size/policy recovery. Driver fallback for old
servers remains. Owned wexhost now binds explicit SSD hosts through the v7
properties with UI-thread lifetime, region and focus-loop management; Explorer
adoption is now gated by WEX_WAYLAND_NATIVE_WINDOWS=1 for isolated tests; AUTO
remains disabled. The compositor also publishes replacement decoration policy
atomically, avoiding a false CSD notification during activation. It now observes
mapped xdg-toplevel parent changes with a lifetime-managed listener and publishes
them through the standard foreign-toplevel interface. Explorer detaches native
child proxies before destroying their owner frame, preserving native lifetimes.
These owner-lifetime fixes add no further Wine fork changes. See WAYLAND_L2.md
for 32/64 verification and worktree paths; L2 remains separate from production.

L2 dd18609 adds a fork-only in-process uxtheme/bridge region contract. A borrowed
outer HRGN and a scoped mask-update flag preserve automatic theme-region ownership
while wexhost excludes the native client. The HRGN is read only on the owning UI
thread; neither property is serialized to the driver/compositor. Existing explicit
application regions keep precedence. Owned code retains compatibility definitions
so master still builds at its production Wine pin. That pin does not gain this
runtime feature until the L2 topic is integrated. In 3fd4865, hosted minimized
frames retain normal content instead of uploading iconic-caption buffers; group
geometry ignores iconic dimensions, readiness can retry after a buffer-size
change, and activation clears the preceding epoch's focus observation. Restore
is explicit before requesting native focus. Compositor e7be9560 rejects focus
requests for minimized groups, preventing a delayed request from reopening them.
An active group's state is driven once through its Wine frame; wexhost's separate
control connection remains the fallback outside an active group. No new protocol
version, WEX_NATIVE_WINDOW field, Unix-call index or public Windows API is added.

The subsequent b971d96 synchronizes the v9 constraint XML. V9 adds a maximum-size
event to native observation, not native resize requests; the driver keeps binding
v8. Compositor 2e88585f includes maximum dimensions in shared size hints, reports
them only to v9 observers, and detects committed XDG constraint changes without
requiring a move/repaint. For wlroots 0.18's missing WM_NORMAL_HINTS notification,
XWayland uses the public XWM event hook and a per-view deferred notification after
wlroots parses the property; pending notifications are removed on destruction.
No X event is consumed or parsed independently, and existing window-size policy
is unchanged. Owned wexhost fills existing max_size fields, preserves state
transitions when coalescing geometry events, and wexshell applies independent
axis limits in WM_GETMINMAXINFO. See WAYLAND_L2.md for compatibility checks.

180d405 synchronizes the v10 private XML across Wine, wexhost and compositor.
Wine's driver still binds v8 and bridge observers bind v9; there is no new Wine
runtime behavior at this checkpoint. Compositor dd65ccef adds serial-specific
XDG hosted resize requests, constraint acceptance, configure acknowledgement,
native-buffer readiness and matching-frame publication. Public scene/buffer
APIs retain old root buffers until atomic handover; supersession and bounded
rollback retain the original geometry. Focus/capture loss starts rollback;
failed rollback restores ordinary native composition. Snapshot listeners and
references are released on either window's destruction. XWayland resize requests
are explicitly unavailable, pending a separate native completion path. The
production pins, WEX ABI, adoption gate and sizing affordances remain unchanged.
The following synchronization merges Gemini's production 71572805 into the L2
topic as c6dac92; it adds no further Wayland behavior. Master keeps the incoming
prefix-split S0/S1 merge and its new pin. Those installer/session/stock changes
are synchronized from their owner rather than edited by this L2 work.
Compositor e8e5a083 requires a content-bearing native commit after acknowledgement
(buffer, damage, viewport, scale or transform); committing only acknowledged xdg
state cannot incorrectly report native readiness. A deterministic before/after
probe covers that separation. b41b65f fixes shared-header dependencies in the
compositor test-client build so window-layout changes rebuild every client.

Wine ac4a1b3 fixes an observed win_data_mutex/USER lock inversion during themed
frame creation/readoption. The private Wayland handle and association callbacks
update scalar state, unlock and post an internal WM_WAYLAND_WEX_UPDATE; the
owning UI thread refreshes current styles/z-order/hosting. The new message is
appended without changing existing message numbers and carries no surface pointer
or stale geometry. Focus/group notifications also post after releasing window
data. Epoch guards and private protocol versions remain unchanged. A CSD/SSD
stress probe fails before the fix, passes 100 cycles in each Explorer architecture
afterward. Compositor 9e4e3d4a only increases the test fixture's stable record
capacity for long stress runs; it adds no runtime compositor behavior.

The L2 move checkpoint adds fork-only v8 frame pointer capture and its Wine
SetCapture hook, guarded by the current focus epoch and active HOST state.
Hosted Move uses Wine's loop only with v8; zone placement echoes are ignored
for these proxies because native observation owns reconciliation. Generic
Wine fixes retain keyboard/menu move loops before a button press, terminate
them on capture loss, and commit pure zone moves without waiting for repaint.
Those generic fixes can be extracted for upstream review; no MR is opened.
The compositor routes pointer warps through normal hit testing with xdg surface
geometry offsets. Explorer activates task-menu Move/Size targets and separates
requested geometry from older observations. Production 2e8bcfa carries only
the shared property definitions needed to compile the existing owned bridge;
the L2 topic merges that header fix. Wine's consumption of resize negotiation
remains pending; the compositor's XDG transaction is implemented separately.
Display Properties, wireless UI and media player replace stock stub modules
through explicit assembly entries, with pristine originals preserved.
Those implementations are project modules rather than source patches in
the retained fork. VM sync resolves the gitlink separately from owned source.

P3b project modules now include wexres (shared resources), themeui (shared theme
engine, used directly by desk.cpl) and msgina (Turn Off/Log Off, called directly
by logonui), plus stobject's registry-driven COM volume/power tray service.
Netshell now lives under src/dlls, owns network tray/status/properties/backend,
and exposes the shared UI to ncpa.cpl. Wireless selection lives in wzcdlg and
is loaded through a typed export by the shell/netshell. Wine's boot DLL registration list includes
stobject and netshell; the shell enumerates
ShellServiceObjectDelayLoad and tolerates missing optional DLLs/services.
Their implementation and interfaces live under src/. Configure
and header installation entries are retained on wineexplorer/11.19 through
d0a0af0681. Search now lives in optional wexsearch with an opaque UI interface;
its class/resource ownership, file search, cancellation and absent-module
checks pass. Browser windows now live in optional wexbrowse behind one
string/flag entry point; taskbar toolbars remain core. See refactor/P3B.md
for extraction acceptance. The complete repository/build/install acceptance
is in refactor/P4.md; P5 assessment keeps unsupported extension replacements
as X commits. The separately pushed P6 candidate passes full build/runtime
smoke without changing the production pin (REBASE.md).

## Elevation boundary: administrator identity (C1, 2026-10-22)

Decision S3 of `ELEVATION_SYSTEM_ROLE_WORKORDER.md`. Applies only while `HKLM\Software\Wine\Elevation\Helper` is
configured (`elevation_enforced()`); with the helper unset nothing changes. Wine commit (working branch
`ccr-work`): `f180417289b`.

- `server/registry.c` (`user_is_administrator`, `admin_group_name`): the server's user is an administrator when the
  group database says so (`getpwuid(getuid())`, `getgrouplist`) for the group `sudo`, or the group named by
  `admin_group=` in `/etc/wineexplorer/sysrun.conf`. That file is read only if it is a regular, root-owned file that
  is not group- or other-writable (checked on the open descriptor, `O_NOFOLLOW`); otherwise `sudo`. The environment
  is never consulted: the user controls it and could name a group they are in. Cached for the server's lifetime, so a
  membership change applies at the next logon.
- `server/process.c` (`create_process`), `server/token.c` (`token_make_standard`): the first token of a session
  made while enforced is filtered as before; for a user outside the group it also loses the Administrators group
  and becomes `TokenElevationTypeDefault` (Medium integrity and the filtered privileges are the filtered token's).
  `standard_user_session` is then set for the server's life.
- `server/token.c` (`create_linked_token`): fails with `STATUS_NO_SUCH_LOGON_SESSION` once `standard_user_session`
  is set (provisional: the native error of `GetTokenInformation(TokenLinkedToken)` on a token without a split is not
  documented; Microsoft only says `TokenElevationTypeDefault` means no linked token).
- `server/process.c` (`grant_process_admin_token`): `STATUS_ACCESS_DENIED` once `standard_user_session` is set.
- The `wex-sysrun` launcher (`tools/wex-sysrun`) ignores the `admin_group` key instead of refusing the file.
- Not done here: the local Administrators group view of netapi32 (`NetLocalGroupGetMembers`, a stub that reports the
  current user), see the work order's "Results, C1".

## Elevation boundary: system role server and launcher wiring (C2, 2026-10-22)

Constraints a to d and f of `ELEVATION_SYSTEM_ROLE_WORKORDER.md`. Active only when the root-owned, not
group/other-writable `/etc/wineexplorer/sysrun.conf` (regular file, checked on the open descriptor, `O_NOFOLLOW`)
names the machine root, and, for the server, only in a process that the setgid launcher started (real gid differs
from the saved gid, effective gid equals the saved gid, and the saved gid is the configured group). Otherwise nothing
changes. The launcher is installed by default (since 2026-10-23; `WEX_SYSRUN_ENABLE=0` opts out). Wine commits (branch `ccr-work`): `0e98e935c36`,
`71fe07ea021`.

- `server/sysrun.c`, `server/sysrun.h` (new), `server/Makefile.in`, `server/main.c` (`sysrun_init`): the server drops
  its effective gid to the real one at once and keeps the system group as saved gid, and sets the process
  non-dumpable (`PR_SET_DUMPABLE 0`) after every `setegid`, so that `fs.suid_dumpable` cannot make it dumpable.
  `sysrun_raise` and `sysrun_drop` raise and drop the effective group.
- `server/process.c`, `server/process.h` (`create_process`): `SO_PEERCRED` of the connection (pid, uid, gid) is
  recorded per process when the system role is active. The `unix_pid` the client sends is not used for this.
- `server/fd.c`: every open, create, mkdir, rename, link and unlink that the server does for a client goes through
  `sysrun_open`, `sysrun_mkdir`, `sysrun_rename`, `sysrun_link` and `sysrun_unlink`, which raise the effective group
  only when the requesting client has the system group (its connection credentials: uid equal to the server's and
  gid equal to the system group). The unlink or rmdir of delete-on-close and disposition runs raised only for a file
  that such a client opened (`closed_fd::sysrun`, inherited by `dup_fd_object`). Everything else, including `ftruncate`
  and `fchmod` on an already opened descriptor, runs with the user's group.
- `server/registry.c`: the machine hives (`system.reg`, `userdef.reg`) come from the fixed machine root of the
  configuration, not from the prefix: `O_NOFOLLOW` on the open, `fstat` must show a regular file of root and the
  system group that others cannot write, else the server refuses to start. (Since R4c, 2026-11-23, they are never
  saved by such a server: session 0 writes them; the rest of this point is history.) They are saved with the raised
  group (`faccessat(AT_EACCESS)` only there) into the existing file, in place (`save_hive_in_place`; a new file would belong
  to the user's uid); a symlink at the hive is never followed on save; a missing file is not created.
  The group is raised for the save only if elevation was enforced by the machine hive loaded at start
  (`machine_hive_saved`, not the live helper value, which a user could set in memory); otherwise the hive keeps the
  stock rule (saved only if the real user can write it), so with the launcher but no helper nothing persists.
- `dlls/ntdll/unix/virtual.c` (`kernel_writewatch_init`): a failed open of `/proc/self/pagemap` with `EACCES` or
  `EPERM` in a non-dumpable process (`PR_GET_DUMPABLE` is 0: the system group of the launcher) logs at WARN, not ERR;
  the fallback is unchanged. `/proc/self/*` of a non-dumpable process belongs to root.
- `server/registry.c` (`key_in_user_tree`): while elevation is enforced and the system role is active, only the
  subtree of the token user's own SID and its `_Classes` count as the user's tree. `HKU\S-1-5-18`, `-19`, `-20` are
  created at start and, like `.DEFAULT`, get the machine default descriptor.
- `dlls/ntdll/unix/sysrun.c` (new), `dlls/ntdll/Makefile.in`, `unix_private.h`: reads the configuration, spawns the
  launcher, and checks a server for a client whose own effective gid is the system group
  (`sysrun_client_is_system`, `sysrun_server_ok`). Such a client refuses a server whose saved gid (from
  `/proc/<pid>/status`) is not the system group, whose ids are not the user's, or whose connection uid differs.
  The image path (`/proc/<pid>/exe`) cannot be compared: it is not readable for the non-dumpable server.
- `dlls/ntdll/unix/server.c` (`server_connect`): the check above; `dlls/ntdll/unix/loader.c` (`start_server`): with the
  configuration and the launcher the server starts through `wex-sysrun wineserver`; if the launcher refuses (exit
  77) a warning is printed and the stock start follows.
- `dlls/ntdll/unix/env.c` (`run_wineboot`): with the launcher a `wex-sysrun wineboot-init` runs first (machine root
  prefix, system group, connected to the user's server by the launcher), then the normal wineboot still does the
  user's part; a refusal prints a warning and only the normal one runs. A client with the system group does not start
  wineboot itself. `programs/wineboot/wineboot.c` (`start_services_process`): does not start `services.exe` again when
  the `SVCCTL_STARTED_EVENT` is already signaled.

## Elevation boundary: the system role, SYSTEM and service tokens (C3, 2026-10-22)

Phases C and D and constraint g of `ELEVATION_SYSTEM_ROLE_WORKORDER.md`. Everything below is active only while the
system role is active (the server was started by the setgid launcher, `sysrun_active`) **and** elevation is enforced
(`HKLM\Software\Wine\Elevation\Helper` set); otherwise stock behavior. Exception: `programs/services` also checks
whether its own token is SYSTEM, which only the system role gives it.
Wine commits (branch `ccr-work`): `edf575a2260`, `9ab7dee645e`, `bd22d5ee0d9`.

- `server/token.c`, `server/security.h` (`token_create_service`, `token_service_account`): primary tokens of
  LocalSystem (S-1-5-18: groups Everyone, Users, SERVICE, CONSOLE LOGON S-1-2-1, Authenticated Users, This
  Organization S-1-5-15, LOCAL S-1-2-0, Administrators (enabled, owner, not mandatory); primary group SYSTEM, B295),
  LocalService (S-1-5-19) and NetworkService (S-1-5-20: the same without Administrators; the account owns what it
  creates), System integrity (S-1-16-16384), `TokenElevationTypeDefault`, no
  linked token. Default DACL: SYSTEM and Administrators for LocalSystem, SYSTEM and the account for the others. The
  privilege and group lists are the native ones measured in docs/ELEVATION_LOCAL_VALIDATION_WORKORDER.md; SeImpersonate
  stays enabled on the service accounts (documented default) and CONSOLE LOGON is provisional (possible task
  artifact); per-task SIDs and the unknown S-1-5-32-* SIDs are not copied (docs/TOKEN_SECURITY_REFERENCES.md).
- `include/winternl.h`, `dlls/advapi32/security.c`, `server/token.c`: privileges 31 to 36 are known (names and LUIDs
  of SeIncreaseWorkingSet 33, SeTimeZone 34, SeCreateSymbolicLink 35, SeDelegateSessionUserImpersonate 36;
  `SE_MAX_WELL_KNOWN_PRIVILEGE` is 36; 31 and 32 have no name), so LookupPrivilegeNameW and LookupPrivilegeValueW
  resolve them. `token_make_filtered` adds SeIncreaseWorkingSet and SeTimeZone (disabled), as the native filtered
  token has. `LookupPrivilegeNameW` fails with ERROR_NO_SUCH_PRIVILEGE for the unnamed LUIDs 31 and 32 instead of
  dereferencing a NULL name. `token_create_admin` is unchanged.
- `server/token.c` (`token_duplicate`): a token whose owner is its user keeps that owner in a copy.
- `server/protocol.def`, `server/token.c` (`create_service_token`), `include/winternl.h`,
  `dlls/ntdll/unix/process.c` (`ProcessWineCreateServiceToken` = 1003, input account number 0 to 2, output the
  token handle): creates such a primary token. Refused with `STATUS_PRIVILEGE_NOT_HELD` without an enabled
  SeTcbPrivilege, with `STATUS_ACCESS_DENIED` for a caller that is not the SYSTEM process of the system role (Wine's
  administrator token holds SeTcbPrivilege too), `STATUS_NOT_SUPPORTED` without the system role.
- `server/token.c` (`create_token`): while elevation is enforced, `NtCreateToken` needs an enabled
  SeCreateTokenPrivilege, which no Wine token has (native: the same privilege, held only by the LSA). Without this
  check a limited process could make an administrator token, impersonate it, and pass every access check.
- `server/sysrun.c`, `server/process.c`, `server/process.h`, `server/thread.c`, `server/mapping.c`
  (`sysrun_process_created`, `sysrun_thread_created`, `sysrun_main_image`): a root process whose connection has the
  system group is protected from the start (process and thread descriptor as below, so a limited
  or standard token cannot open it with any dangerous right) and gets the SYSTEM token when its main image is verified: the
  mapped file's device and inode (`fstat` of the server's descriptor) must equal `services.exe`, `wineboot.exe` or
  `winedevice.exe` of the machine root's `system32` (or `wineboot.exe` and `winedevice.exe` of `syswow64`). The NT
  path is never used, it goes through the user's prefix links. Any other image: its raised file access ends at once and
  the process is killed from the main loop (a timer, 10 ms later: killing it inside its own request crashed the server). A child gets its parent's token or the one it is given and a
  descriptor from it when that token is SYSTEM, LocalService or NetworkService. The connection credentials of a
  child are those of the process that made the socket pair, so the server clears `peer_gid` for a child with a
  service-account token: it never gets the system group's file access.
- `server/token.c` (`set_token_integrity_level`): while elevation is enforced, raising a token's integrity level
  needs an enabled SeTcbPrivilege in the caller's process token (`STATUS_PRIVILEGE_NOT_HELD`), lowering does not (as
  on Windows; measured natively, docs/TOKEN_SECURITY_REFERENCES.md).
- `server/sysrun.c` (`protect_object`): the descriptor of a system role process or thread is SYSTEM (and the service
  account) full control, Administrators query + read the descriptor, Users and Authenticated Users the limited query +
  SYNCHRONIZE (thread: `THREAD_QUERY_LIMITED_INFORMATION`), as Windows does for service processes. Full access needs
  an enabled SeDebugPrivilege.
- `server/token.c` (`check_object_access`): an enabled SeDebugPrivilege opens any process or thread whatever its
  descriptor says (Windows does the same), while the system role is active. A filtered or standard token has no
  SeDebugPrivilege; an elevated administrator token has it disabled until the program enables it.
- `server/sysrun.c` (`sysrun_check_process_access`), `server/hook.c` (`set_hook` with a thread or process),
  `server/queue.c` (`attach_thread_input`), `server/console.c` (`AttachConsole`): the requests that name another
  process or thread by id instead of by handle are checked against its descriptor.
- `server/registry.c` (`boot_state_paths`): `Control\ServiceCurrent` and `Control\ComputerName\ActiveComputerName` are
  Users-writable only while the system role is **not** active (no launcher: services.exe and `wineboot --init` run
  limited); with it they are written as SYSTEM and the grant is gone.
- `dlls/ntdll/unix/sysrun.c`, `process.c`, `loader.c`, `unix_private.h` (`sysrun_must_drop_group`,
  `sysrun_prepare_child`, `sysrun_early_init`): a client with the system group that starts a process with a token
  other than SYSTEM (or none) drops the group in the forked child (`setresgid(gid, gid, gid)`, the child cannot get
  it back) before the loader is executed. The child marks itself not dumpable first thing (`WINESERVICENODUMP`), and
  so do its children, so the user cannot ptrace it. Shortcut: a short window between the exec and the flag.
- `programs/services/services.c` (`has_system_role`, `get_service_token`, `service_start_process`,
  `process_create`): with the SYSTEM token services.exe starts every service with `CreateProcessAsUserW` and the token
  its `ObjectName` names (empty or `LocalSystem`; `NT AUTHORITY\LocalService`; `NT AUTHORITY\NetworkService`).
  Any other name fails with `ERROR_SERVICE_LOGON_FAILED` for now (a user account needs a logon). The control pipe of a
  service has a descriptor for SYSTEM and the account. services.exe sets its own token's default DACL to
  SYSTEM, Administrators and Authenticated Users (read, write, execute): objects with no descriptor (the
  `\pipe\svcctl` endpoint, `__wine_SvcctlStarted`) are created from it. Without the system role nothing changes.
- `programs/services/rpc.c`, `services.c`, `services.h` (`load_service_security`, `check_client_access`,
  `svcctl_QueryServiceObjectSecurity`, `svcctl_SetServiceObjectSecurity`): the descriptor of a service is the
  binary `Security` value of its registry key, else the native default; `SetServiceObjectSecurity` needs `WRITE_DAC`
  on the service handle, takes the DACL only (shortcut) and writes the value; `QueryServiceObjectSecurity` returns
  owner, group and DACL (it was `ERROR_CALL_NOT_IMPLEMENTED`). `dlls/sechost/service.c`
  (`QueryServiceObjectSecurity`, `SetServiceObjectSecurity`) call these over RPC; they were a semi-stub (an empty
  DACL) and `return TRUE`. **Ungated**: this is the documented behavior, for every services.exe, with or without the system role or enforcement.

## Elevation boundary: the elevation broker (plan step 4, 2026-10-23)

`ELEVATION_BROKER_WORKORDER.md`, items 1 and 2. Everything below is active only while the system role is active and
elevation is enforced; otherwise stock behavior (the build files and the service entry are the only ungated parts).

- `configure.ac`, `include/Makefile.in`, `loader/wine.inf.in`: the project program `programs/wexelevate` (source in
  WineExplorer `src/programs/wexelevate`, header `include/wexelevate.h`) is built and installed; `wine.inf` registers the
  demand-start LocalSystem service `wexelevate` ("Application Information", `[WexElevateService]`, all four
  `[DefaultInstall*.Services]` lists) with a `Security` value that lets Authenticated Users query and start it (a
  binary self-relative descriptor, `O:SYG:SYD:(A;;0x2019d;;;AU)(A;;0x2a1fd;;;SY)(A;;0xf01ff;;;BA)`, the default
  descriptor plus `SERVICE_START` for users). Always.
- `server/token.c` (`create_linked_token`): while elevation is enforced, a caller that is the system role's SYSTEM
  process (SYSTEM user, system group, enabled SeTcbPrivilege) gets the linked token as a **primary** token
  (native N6); everybody else still gets the identification-level token. Stricter than N6: Wine's administrator token
  holds SeTcbPrivilege too.
- `server/token.c`, `server/security.h` (`token_is_elevated`, `token_protect_elevated`), `server/sysrun.c`
  (`sysrun_process_created`, `protect_object`): **B8.** The server applies mandatory integrity labels to token
  objects but not to process and thread objects (no label, no descriptor, any access granted), so a process whose
  token is the full half of a split token gets the descriptor of a system role process: SYSTEM and the full token's
  Administrators full control, Users and Authenticated Users the limited query and SYNCHRONIZE; so do its threads.
  **The owner is Administrators, not the user**: an owner always gets WRITE_DAC, so a limited token of the user
  would rewrite the descriptor. The token object of an elevated process gets a descriptor of SYSTEM and
  Administrators only. Any other new process whose connection has the system group loses the raised file access
  (`peer_gid` cleared): its Unix process dropped the group.
- `server/token.c` (`open_token`): while the system role is active and elevation is enforced, opening the token of
  another process needs `PROCESS_QUERY_INFORMATION` (a thread: `THREAD_QUERY_INFORMATION`). Stock Wine asks for no
  right at all, so a limited process could open the full token of an elevated process of its user and impersonate it.
  Since 2026-11-23 an open that only reads the token needs just the limited query right (see the entry at the top).
- `server/sysrun.c` (`system_images`): `drive_c/windows/system32/wexelevate.exe` may be the main image of a system
  group root process (B1). Dormant until the launcher accepts the broker as a mode; the broker is started by
  services.exe as a LocalSystem service and does not need it.
- `dlls/ntdll/unix/sysrun.c` (`sysrun_must_drop_group`): **B7.** A client with the system group keeps it for a child
  whose token has `TokenElevationTypeFull` (an elevated process), in addition to the SYSTEM token. The process stays
  non-dumpable (its effective group differs from its real group).

## Elevation boundary: consent work order, Part A, the read lease (plan step 6, 2026-10-24)

`ELEVATION_CONSENT_WORKORDER.md`, Part A. **No stock Wine file is changed.** Project modules only: `dlls/wexhost`
(new `lease.c`, three new exports `WexLeaseTake`, `WexLeaseArm`, `WexLeaseRelease`; the Unix side uses the stock ntdll
exports `wine_server_handle_to_fd` and the `list_processes` server request, both unchanged) and `programs/wexelevate`.
The broker holds a Linux read lease on the frozen image until the elevated process exits; a write open ends that
process. Active only inside the broker, which runs only with the system role.

## Elevation boundary: consent work order, Part B, click consent (plan step 6, 2026-10-24)

`ELEVATION_CONSENT_WORKORDER.md`, Part B. **No stock Wine file is changed.** Project programs only: `programs/wexelevate`
(starts the consent window itself when `ConsentPromptBehaviorAdmin` is 2 or 5; otherwise unchanged, `ERROR_NOT_READY`) and
`programs/consent` (new `/broker` and `/image` arguments, a 32768-character command line, details shown in full; the test hook
exists only in a copy that the test harness compiles). The existing server protection of system-role processes covers the consent
window; nothing was added to it.

## Elevation boundary: the secure desktop (plan step 5, 2026-10-24)

`ELEVATION_SECURE_DESKTOP_WORKORDER.md`, phases 1 to 4. Stock Wine files changed:
- `server/winstation.c`, `server/user.h`: `SwitchDesktop` (`set_input_desktop`) needs `DESKTOP_SWITCHDESKTOP` on the handle and
  a desktop of the caller's own window station (**not gated**: Windows behavior; the user32 and win32u suites give the same
  result before and after). While the secure desktop is the input desktop only a process of the system role may switch;
  the winstation records the process that switched to it and the desktop to return to (`input_owner`, `return_desktop`), and
  `winstation_process_killed()` gives the input back when that process dies. `create_desktop`: the names `Winlogon` and
  `Screen-Saver` are reserved for the system role, a desktop named `Winlogon` made by the system role is marked secure,
  and `WINSTA_CREATEDESKTOP` is checked on the window station handle (gated, see below). `cross_desktop_denied()`.
- `server/queue.c`: hardware input (`send_hardware_message`, also `NtUserCallHwndParam(SendHardwareInput)`) is accepted only
  when the sender's desktop, the target window's desktop and the input desktop are one, for every desktop; a host event no
  longer flips the input desktop (**not gated**: Windows behavior, see the work order's "Decisions"). `send_message`
  (which also posts) refuses a receiver on another desktop (gated).
- `server/hook.c`: a thread hook on a thread of another desktop is refused (gated).
- `server/window.c`: `set_window_pos`, `set_window_info`, `set_parent`, `set_window_owner`, `get_window_text` and
  `set_window_text` refuse a window of another desktop (gated; the caller survey is in the work order).
- `server/sysrun.c`, `server/sysrun.h`, `server/process.c`: `sysrun_process_is_system()`, `sysrun_desktops_enforced()` and the hook
  in `process_killed()`.
- `dlls/winex11.drv/secure.c` (new), `x11drv_main.c`, `x11drv.h`, `window.c`, `Makefile.in`: a process on the desktop named
  `Winlogon` (other than `explorer.exe`, the desktop manager) takes a dimmed snapshot of the screen when the driver loads
  and, before its first window, covers the screen with a full-screen override-redirect window and grabs the keyboard and
  the pointer; its windows are not managed. Nothing else changes in the driver.
"Gated" means: only while the launcher-started server has the system role and elevation is enforced (`sysrun_desktops_enforced()`);
otherwise stock behavior. Project programs: `programs/wexelevate` (makes `WinSta0\Winlogon`, switches, policy values) and
`programs/consent` (`/secure`, `/ppid`).

## Elevation boundary: callers use the broker (plan step 7, 2026-10-24)

`ELEVATION_CALLERS_WORKORDER.md`. Every change is active only while the elevation helper is configured (the "not unset" rule of
`kernelbase` and `ntdll`); with it unset each caller behaves as before, byte for byte. Stock Wine files changed:
- `dlls/shell32/shlexec.c`: `run_elevation_helper()` (run the helper program, trust its exit code) is gone. `SHELL_ExecuteW`, with
  the helper configured, sends the `runas` verb (when the caller is not elevated already) and a `CreateProcess` that fails with
  `ERROR_ELEVATION_REQUIRED` to the broker through `execute_with_broker()`: it loads `wexhost.dll` (system directory only), calls
  its export `WexElevateRun` with the resolved image, the full command line, the working directory, the environment and the show
  state, and returns the broker's process handle for `SEE_MASK_NOCLOSEPROCESS`. If `wexhost.dll` or the export is missing the
  launch fails with `ERROR_NOT_SUPPORTED`; nothing falls back to a linked token. An invalid helper value still fails closed as before.
  Error mapping (`ShellExecuteEx`): the broker's Win32 error is the last error; `hInstApp` is `SE_ERR_FNF`, `SE_ERR_PNF`,
  `SE_ERR_SHARE`, `SE_ERR_OOM` for the matching file and memory errors and `SE_ERR_ACCESSDENIED` for everything else
  (cancel 1223, standard user 50, no policy 21, timeout 1460, consent window 1062, changed image 1392).
- `dlls/shell32/tests/shlexec.c` (`test_elevation`): the helper-exit-code cases (approving and declining helper programs) are
  replaced by the new rule: with a helper configured and no broker that approves, `ShellExecuteEx` fails and returns no handle.
- `dlls/msi/custom.c`, `dlls/msi/msipriv.h`: `msi_install_through_broker()` starts `msiexec.exe /i <package> <UI switch> <properties>` once
  through the broker for a per-machine install by a limited administrator and returns the exit code of the elevated `msiexec`
  (cancel becomes `ERROR_INSTALL_USEREXIT`); the caller's log file (`gszLogFile`, set by `msiexec /l`) is passed on as `/l+*v <file>` so the elevated `msiexec` keeps writing the same log (it was lost before); `msi_package_file_is_machine()` (reads ALLUSERS and the registered context from the package file, read-only) is in `package.c`. `get_admin_token()` (custom action
  server) no longer returns a linked token while the helper is configured: a per-machine install runs wholly in the elevated
  `msiexec`, a per-user install does not elevate.
- `dlls/msisip/main.c` (`MsiSIPVerifyIndirectData`, `MsiSIPCreateIndirectData`, were stubs) and `dlls/wintrust/softpub.c`
  (`SOFTPUB_VerifyImageHash`): the Authenticode digest of a Windows Installer package is now computed and checked
  (`WinVerifyTrust` gives `TRUST_E_BAD_DIGEST` for a changed package; before it said success without looking at the
  package, "Cannot verify hash ... 1.3.6.1.4.1.311.2.1.30"). The digest is the one Windows signs: a walk over the
  compound file itself (directory order, stream contents, storage CLSIDs; `\5MsiDigitalSignatureEx`, a digest of the
  names, sizes, times and flags, is checked too). Checked against four Microsoft-signed packages that Windows
  reports as valid, and a one-byte change. The SIP is called through `pfVerify` for that one object id only.
- `dlls/msi/package.c` (`copy_is_frozen_file`, called after the two `CopyFileW` of the package into the Installer
  cache): when the environment has `WEXELEVATE_DOC_PATH` and `WEXELEVATE_DOC_SHA256` (set by the elevation broker for
  the package it froze) and the package being copied is that path, the copy must have that SHA-256, else
  `ERROR_FILE_CORRUPT`. Nothing happens without those variables. This closes the gap between the broker's last
  check and the copy (a path replaced meanwhile). The function is now `msi_copy_is_frozen_file` (declared in
  `msipriv.h`); `publish_patches` (`action.c`) calls it after the copy of a patch package into the Installer cache,
  same rule (`ERROR_FILE_CORRUPT`, the copy is deleted).
- `dlls/msi/registry.c`: the Installer keys are opened with all access first, as before, and with read access when that
  is denied (a limited administrator token), so that a per-machine product is found (`ERROR_UNKNOWN_PRODUCT` before).
- `dlls/msi/msi.c` (`MsiConfigureProductExW`) and `dlls/msi/custom.c` (`msi_install_through_broker`): a limited
  administrator who removes, repairs or patches a per-machine product by its product code (`msiexec /x {code}`,
  `/p`) goes through the broker like a package install (`msiexec /i {code}` with the properties, `REMOVE=ALL` for removal).
- `programs/msiexec/msiexec.c`: `/norestart` sets `REBOOT=ReallySuppress`, `/forcerestart` sets `REBOOT=Force`, `/promptrestart` is accepted (the default); before, `/forcerestart` was taken for the repair option `/f` and `/norestart` became a property, so a restart switch never reached the installer (nor the elevated `msiexec` of the broker).
- `dlls/msi/msi.c` (`MsiInstallProductW`), `dlls/msi/action.c` (`MSI_InstallPackage`): the two call sites. The first runs before the
  package is opened, because opening copies the package into `C:\Windows\Installer`, which a limited token cannot write.
- `programs/msiexec`: not changed.
Project modules: `dlls/wexhost` (`elevate.c`, export `WexElevateRun`, imports `advapi32`), `include/wexhost.h`, `include/wexelevate.h` unchanged.

## In place of stock behavior (deliberate)
| Area | Change | Gate |
|---|---|---|
| `dlls/winewayland.drv` xx-zones-v1 | optional shared per-socket coordinate zone; volatile registry token supports independently launched processes; map/move positioning and feedback with surface scaling and tracked xdg geometry offset | only when compositor advertises xx_zone_manager_v1; upstream/winewayland-zones aed8b9599c + 01607e166c; retained 853c5b02c7 + 1bab2dda87 on codex/wayland-integration; seven placements match X11 exactly at 100% and within 1 px at 150% |
| `dlls/winewayland.drv`; `include/wexwayland.h` | privileged layers, shared-handle cross-process relative stacking, native activation hook and minimized restore; generic scalar role/edge/size properties, no class checks | optional wex_window_manager_v1; ce019d67c7 + header correction 996f87f33f; activation/configure a83412b0ed; maximized work-area borders e3be0174be; shared atoms 97eb62958c; focus acknowledgement 89735ec1ef; background restore/logical stacking 624720e2b6; native focus loss with stale-event guard ea0654efdb; v1 same-connection fallback; v2 compositor 9a47d74 passes 26/26 |
| `dlls/win32u/message.c` | skip implicit click activation of a WS_EX_NOACTIVATE root | generic Win32 style fix 8f1717c8f3; verified private Wayland and X11; upstream baseline incorrectly activated it |
| `programs/explorer/desktop.c`, `explorer.c` | /shell without /desktop starts the plugin on the driver's desktop and skips display mode changes | explicit /shell only; d7d46937a3 included in accepted 05286f7c90; native Wayland shell passes |
| `programs/explorer/desktop.c`, `explorer.c`; `include/wexshell.h` | load the versioned wexshell.dll plugin for the Windows-style shell and route its browser/applet commands; implementation lives in project modules under `src/dlls` (wexshell, wexres, themeui, msgina), while the stock host retains desktop creation, clipboard, COM registration and its message loop | shell startup only when `EnableShell=1` (`HKCU\Software\Wine\Explorer\Desktops\<name>`), named `shell`, or requested with `/shell`; missing/incompatible plugin uses stock behavior |
| `programs/explorer/desktop.c` | `/shell` switch (before the program to run) enables the shell for that desktop; used by the Winlogon-style session script | only when given |
| `programs/explorer/explorer.c` | `/wlan`, `/netstatus`, `/netprops` helper switches; `::{CLSID}` paths and `/e` accepted | token-based, only when given as arguments |
| `dlls/desk.cpl` | theme/background/appearance/settings pages added in front of Wine's Settings page; installed theme discovery, isolated style previews, direct shared themeui Apply, host-supported modes and keep/revert confirmation (see DISPLAY.md); themeui now persists Classic colors before cross-process reload | always |
| `dlls/uxtheme` (`msstyles.c`, `msstyles_v4.c`, `draw.c`, `property.c`, `msstyles.h`) | Binary Vista-format VARIANT parsing, typed properties, WIC PNG decoding, DPI variants and atlas regions; ApplyTheme reads typed SysMetrics | always; reviewed fork through f0108dc; standard-only four commits c16f0bda39..43c139255b, including fixes; full MIT notice, no unused generated tables; source-built tests pass both architectures |
| `dlls/uxtheme/system.c` | MUI/filename documentation and fabricated scheme display-name fallbacks for installed styles lacking localized strings | fork-only convenience behavior; excluded from the cleaned upstream series and its assertions |
| `dlls/uxtheme` (`system.c`, `msstyles.c`, `metric.c`) | implement private ordinal 16 `OpenThemeDataFromFile`; metrics follow the supplied theme handle; activating a preview applies metrics even when its classes are already parsed | always |
| `dlls/uxtheme/msstyles.c` | convert non-client theme font heights from points to 96-DPI pixels; trim token whitespace before a comma (`MSSTYLES_GetNextToken`) | always; token trimming is independent of the rest |
| `dlls/uxtheme/system.c`, `uxthemedll.h` | watch ThemeManager registry changes and reload the active theme in other processes without reapplying global metrics | theme queries/opening theme data |
| `dlls/winex11.drv/window.c` | virtual desktop resize does not wait for fullscreen hint acknowledgements; standalone shell sessions have no host window manager to supply them | virtual desktop root window only |
| `programs/wmplayer` | Wine's stub `main.c` replaced by ReactOS mplay32 | always |
| `programs/secedit` | Wine's 22-line stub replaced by `src/programs/secedit` (`/export` and `/configure` for the lockout policy and the consent options; docs/GROUP_POLICY.md, "Local policy"); listed in `src/stock-replacements.txt` | always |
| `dlls/shdoclc` | icon 190 (Wine's `iexplore.ico`): `iexplore.inf` names it as the Internet Explorer desktop icon, stock Wine has none | always |
| `programs/calc`, `programs/mspaint` | new programs (ReactOS calc; own mspaint) | always |
| `dlls/ntdll/unix/system.c` | `SystemPowerCapabilities.SystemBatteriesPresent` uses Wine's existing `fill_battery_state` helper with zero-initialized state; `SystemBatteryState` and its sysfs implementation are already stock in wine-11.19 | always (replaces the hard-coded FALSE capability; no-battery state remains FALSE) |
| `server/fd.c` | recompute the DST-adjusted timezone bias when DST starts/ends (a long-running session never saw it before) | always (bug fix) |
| `dlls/ntdll/unix/system.c` | drop the cached zone info when `/etc/localtime` changes | always (bug fix) |
| `dlls/kernelbase/locale.c` | preserve a locale selected through Regional and Language Options while the remembered Unix locale remains unchanged; a changed Unix locale becomes the new default | always; upstream suitability requires review in P0 |
| `dlls/user32` (`cursoricon.c`, `user_private.h`, `sysparams.c`, `defwnd.c`) | load system cursor schemes from `HKCU\Control Panel\Cursors` and cache the file-backed cursors, falling back to built-ins; `reset_scheme_cursors()` flushes cached cursor handles on `SPI_SETCURSORS` and `WM_SETTINGCHANGE` for live scheme updates | system cursor resource loads; cache/refresh semantics require review in P0 |
| `dlls/win32u` (`window.c`, `input.c`, `defwnd.c`), `dlls/user32/misc.c` | `RegisterShellHookWindow`/`DeregisterShellHookWindow` implemented: the desktop's taskman window gets the registered `SHELLHOOK` message for window created/destroyed/activated/redraw/flash | always (no cost without a registered window except one server call per event) |
| `dlls/mmdevapi` (`audiovolume.c`, `unixlib.h`), `dlls/winepulse.drv` | `IAudioEndpointVolume`: master volume and mute of the default device through the driver (PulseAudio/PipeWire); two new unix calls `get/set_endpoint_volume`; other drivers (alsa, oss, coreaudio) return E_NOTIMPL; the wow64 table of winepulse has stubs, so 32-bit callers get E_NOTIMPL for now | always |
| `dlls/winex11.drv/window.c` (`sync_window_position`, `restack_below`, `visible_window_before`, `create_whole_window`), `event.c` (`set_input_focus`) | in a virtual desktop, a window that is not the top one is restacked in X directly below the window it follows in the Win32 z-order (stock only ever raises, for the sake of window managers), and focusing a window no longer raises it in X; without it an activated window covers topmost ones such as the taskbar. Since Wine e71d91ab13e (2026-11-24) an X window is also put in its Win32 place as soon as it is created: X puts a new window on top, and a visible window that gets a new X window (a layered one does, for its visual) covered the windows above it, so Edge's first-run page hid its own sign-in window (B107) | only in a virtual desktop, unmanaged windows |
| `dlls/winex11.drv/event.c` (`X11DRV_ActivateWindow`) | in a virtual desktop the window that becomes active is raised to the top of the Win32 z-order, as Windows does on activation (Wine leaves it to the X window manager, and the row above removed the X raise); the X stacking follows, below topmost windows. Before, clicking a window or its taskbar button activated it without bringing it to the front | only in a virtual desktop, unmanaged windows |
| `dlls/winex11.drv/event.c` (`set_input_focus`) | in a virtual desktop `XSetInputFocus` uses `CurrentTime` instead of the thread's last message time converted through the process's own X clock offset: a process whose first X event came late (the shell at boot) stamped its requests too early, the X server ignored them as older than the last focus change, and a window became active in Win32 while X kept the keyboard on another process's window, so wineserver sent the keys there (B178: the consent prompt active, the password typed into Startup and Recovery). No window manager takes part and wineserver already orders the foreground changes, so the latest request wins; without the timestamp only the foreground window may take the focus, so a thread that has just lost the foreground cannot take the keys back when one of its windows maps | only in a virtual desktop |
| `dlls/win32u/sysparams.c` (`SPI_SETWORKAREA`/`SPI_GETWORKAREA`) | the work area is the monitor's and every process sees it, like on Windows and ReactOS (stock kept it per process, so windows maximized in other processes covered the taskbar): it is written to the monitor's registry key, the monitor serial is bumped so other processes reload, and a volatile copy in `HKLM\Software\Wine\WorkArea` (by monitor path) is applied again whenever the monitors are rebuilt from the driver, which every process entering a virtual desktop does; it is dropped once it no longer fits the monitor. `SPI_GETWORKAREA` reads the primary monitor every time. As on Windows, the rectangle has to lie on one monitor, and a non-zero uiParam (the taskbar passes TRUE) fits the maximized windows of that monitor to the new work area | always (only matters once something sets a work area) |
| `dlls/shell32` (`shell32.rc`, `shresdef.h`, `shell32.rgs`) | Windows XP names in the namespace: string 8964 "Recycle Bin" (was "Trash", with the delete prompts worded like XP), new string 9227 "My Documents" as the `LocalizedString` of CLSID_MyDocuments (string 46 stays the folder name "Documents") | always |
| `dlls/shell32/shell32.rc` | icon 32 (`IDI_SHELL_EMPTY_RECYCLE_BIN`, Wine's own `trash_file.ico`): stock Wine defines the id and returns it for `SIID_RECYCLER`, but has no such icon, so an empty Recycle Bin was drawn blank | always (bug fix) |
| `dlls/shell32/iconcache.c`, `shellord.c` (`FileIconInit`) | shell32's own icons can be replaced through `HKLM\...\Explorer\Shell Icons` like on Windows and ReactOS (stock Wine only did it for overlays): value `n` replaces icon index n, an icon asked for by resource id stands for index id - 1 for the first 54 icons (no gaps there), and beyond that a value named after the negative id (`-137`) is used, which Windows has no use for. A replacement that cannot be loaded falls back to shell32's icon. WineExplorer addition: the icons of a module in the system directory (Control Panel applets such as `desk.cpl`) are taken from the file named by the value of that module's name (no extension) in `HKCU\Software\WineExplorer\Module Icons`, with the module's own icon ids; other modules are never replaced. `FileIconInit(TRUE)` (was a stub) reloads the cached icons of shell32 and of system modules in place so a theme change shows without new image indexes. Explorer writes both keys from the theme's icon pack (`src/dlls/wexres/shellres.c`) | always (only matters when Shell Icons or Module Icons has values) |
| `server/winstation.c` (`remove_desktop_user`), `include/ntuser.h` | new Wine desktop flag `DF_WINE_SHELL_DESKTOP`: a desktop with it is not timed out when only its owner is left (stock wineserver unlinks the desktop's name and posts `WM_CLOSE` then; with a shell that happened whenever the shell was alone and one of its threads ended, and new programs could no longer open the desktop). Explorer sets it in shell mode | only on desktops that have the flag |
| `dlls/shell32/folders.c` (`IExtractIconW::GetIconLocation`) | a shortcut without an icon of its own shows the icon of its target, as on Windows and ReactOS (stock Wine showed the blank file icon, e.g. for the Start menu shortcuts in search results); shortcut targets use the default fallback to prevent recursive icon lookup through cycles | always (bug fix) |
| `dlls/comctl32/propsheet.c` (`PROPSHEET_SetWizButtons`) | when the focused wizard button ends up disabled or hidden (Next swapped for Finish), the focus moves to the default button; before, nothing had the focus on a wizard's last page and Enter did nothing | always (bug fix) |
| `dlls/comctl32/imagelist.c` (`add_dib_bits`) | an image without alpha clears the item's alpha flag; before, replacing a 32-bit image with one without alpha (`ImageList_ReplaceIcon`) kept the flag and the new image drew fully transparent | always (bug fix) |
| `dlls/shell32/shellord.c` (`SHFindFiles`) | opens the Search Results folder (`explorer.exe ::{E17D4FC0-...}`, whose window shows the Search Companion) like Windows and ReactOS, honoring `REST_NOFIND`; was a stub returning FALSE. The folder to look in and saved searches are not passed yet | always |
| `dlls/user32/user32.rc` (`SYSMENU`) | the window menu ends with Close, as on Windows: Wine's "About Wine" item and its separator are removed (the `SC_ABOUTWINE` handler stays, unused) | always |
| `dlls/shell32` (`shlview_cmenu.c`, `new_menu.c`, `shlfileop.c`, `shlview.c`, `shell32.rc`) | Windows XP folder background menu (View, Arrange Icons By, Refresh, Paste, Paste Shortcut, New, Properties); New lists Folder and the ShellNew file types and starts renaming the new item; `FOF_RENAMEONCOLLISION` names copies "Copy of X"; Create Shortcut / Paste Shortcut implemented; items added by path notifications are read again for sizes and dates; notifications for items outside the folder (they are recursive) are ignored and a move in or out shows as an add or a removal; the background menu takes the "pastelink" verb | always |
| `dlls/shell32` (`shlfolder.c` `SHELL32_BindToChild`, `folders.c`) | folder shortcuts work as on Windows: a folder whose desktop.ini names `CLSID_FolderShortcut` opens the folder its `target.lnk` points to; a desktop.ini `IconFile` is used (it was read and dropped) | always |
| `dlls/shell32` (`shfldr_fs.c` display names, `shlview_cmenu.c` Send To) | a folder is shown by its desktop.ini `LocalizedResourceName` (not for parsing; for editing too, and a rename sets it, cab19c6e), as Windows shows "Documents" by another name; the item menu has Send To (Desktop (create shortcut), My Documents, SendTo-folder shortcuts, removable drives) | always |
| `dlls/shell32` (`brsfolder.c`) | SHBrowseForFolder returns the target of a folder shortcut unless `BIF_NOTRANSLATETARGETS`, as Windows does | always |
| `dlls/shell32` (`shlview.c` keys, `shlfileop.c`, `shell32.rc` confirmations) | Ctrl+A, Ctrl+C, Ctrl+X and Ctrl+V in the shell view; the delete confirmations use the XP captions (Confirm File Delete, Confirm Folder Delete, Confirm Multiple File Delete, Confirm File Replace) and name the item by its display name | always |
| `dlls/shell32` (`shfldr_mycomp.c`, `shell32.rc`) | drives without a label are named "Local Disk (C:)", "CD Drive (D:)" and so on, with that Type; columns "Total Size" and "Free Space"; `HideMyComputerIcons` (set for Control Panel in `wine.inf`) hides an item from the My Computer window but not from folder trees | always |
| `dlls/shell32` (`pidl.c`, `shell32_main.c`) | file system folders have the type "File Folder" (Windows wording) | always |
| `dlls/shell32` (`shell32.rc`, `shresdef.h`) | string 21785 "Shared Documents" (the Windows XP id), the LocalizedResourceName Explorer gives Public\Documents | always |
| `dlls/shell32` (`shell32.rc`, `shresdef.h`) | strings 0x7143-0x7145 "Shared Music", "Shared Video", "Shared Pictures" (XP ids), the names Explorer gives Public Music, Videos and Pictures | always |
| `dlls/shell32` (`undo.c`, new; `shlfileop.c`, `shfldr_fs.c`, `recyclebin.c`, `shlview.c`, `shlview_cmenu.c`) | Undo as on XP: SHFileOperation with FOF_ALLOWUNDO and renames in the view record their items; the background menu shows "Undo Rename/Move/Copy/Delete" (verb "undo", Ctrl+Z in the view); undoing a delete restores the item from the trash. The view finds notified items by name, resets edited labels and appends notified items at the end | always |
| `dlls/comctl32` (`listview.c`, also built as comctl32_v6) | LV_VIEW_TILE (v6 only): LVM_SET/GETTILEVIEWINFO (tile size, lines), LVM_SET/GETTILEINFO (per item columns); a tile has the normal icon at the left and the name with its detail lines (gray) next to it, laid out like the small icon view | always |
| `dlls/comctl32` (`listview.c`) | groups (v6) in the icon, small icon and tile views: LVM_ENABLEGROUPVIEW, LVM_INSERTGROUP, LVM_REMOVE(ALL)GROUP(S), LVM_HASGROUP, LVM_SET/GETGROUPINFO, LVM_MOVEITEMTOGROUP, LVIF_GROUPID; each group is laid out in rows under an XP header (blue bold name over a fading line). Not in the details view | always |
| `dlls/comctl32` (`listview.c`) | type-ahead: a space continues a search in progress ("my p" finds My Pictures) | always |
| `dlls/comctl32` (`listview.c`) | LVM_SETBKIMAGE offsets: the image stays at its place in the window (Explorer's folder watermarks in the bottom right corner) and the list draws it again when it scrolls or is resized | always |
| `dlls/comctl32` (`listview.c`) | a selected item keeps its highlight box when the text background is CLR_NONE, as on Windows | always |
| `dlls/shell32` (`shlview.c`, `shell32.rc`, `shell32.rgs`, `shfldr_fs.c`, `shfldr_mycomp.c`, `shellpath.c`, `shell32_classes.idl`) | My Computer lists XP's Files Stored on This Computer (Shared Documents, a new namespace folder with XP's CLSID {59031A47-...}, and My Documents named "<user>'s Documents"), then its drives in XP's groups: Hard Disk Drives, Devices with Removable Storage, Network Drives, Other; drives and folders have no detail lines in Tiles. The folder's `Initialize` takes the CLSID from the last item of its pidl, so My Computer\My Documents gets its path without asking My Computer (which bound it again, a stack overflow) | always |
| `dlls/shell32` (`shlview_cmenu.c`, `shell32.rc`), `dlls/comctl32` (`comctl32.rc`) | file Properties as XP: "test Properties" title (comctl32's PSH_PROPTITLE caption "%s Properties"), Type of file, Opens with (registered program name) and Change... (Open With, always), Size and Size on disk with exact bytes, XP date format, Read-only; the page keeps its icons | always |
| `dlls/shell32` (`shfldr_fs.c`, `changenotify.c`) | drag and drop: a folder item is its own drop target (files take none); Drop moves, copies or makes shortcuts (CF_HDROP from the shell or other programs) with XP's default effect (move on the same drive, else copy; Ctrl copies, Shift moves, Ctrl+Shift links), undoable; change notifications of a rename or move reach the watchers of either item's folder | always |
| `dlls/shell32` (`shlview.c`) | the view watches its folder on disk (FindFirstChangeNotification) and takes the folder's items again when other programs change it: new items at the end, gone ones removed, the selection kept | always |
| `dlls/shell32` (`new_menu.c`), `loader/wine.inf.in` | New > Shortcut: ShellNew Command handlers (HKCR\.lnk\ShellNew "rundll32.exe appwiz.cpl,NewLinkHere %1") come after Folder, before the separator | always |
| `dlls/appwiz.cpl` (`createlink.c`, new; `appwiz.rc`, `appwiz.cpl.spec`, `shortcut.bmp`) | NewLinkHere(A/W): Windows XP's Create Shortcut wizard (location with Browse..., then the name; .lnk for items, .url for Internet addresses); the picture is XP's from the resource pack, else ReactOS' | always |
| `dlls/shell32` (`shlview.c`, `shell32.rc`) | View > Tiles: 48 pixel icons (SHIL_EXTRALARGE) with the type and size of files (none for folders) under the name; icons and tiles are laid out in rows (no LVS_ALIGNLEFT), as on XP | always |
| `dlls/shell32` (`shlview.c`, `shell32.rc`) | View > Thumbnails: 96 pixel framed pictures of images (GDI+), the 48 pixel icon for other items, folders as XP's large folder (the Shell Icons folder icon) holding up to four of their pictures; the list is laid out again after it is filled; a selected thumbnail keeps its picture and gets XP's thick frame of the selection color | always |
| `dlls/shell32` (`shlview.c`, `shell32.rc`) | View > Filmstrip (FVM_THUMBSTRIP) in picture folders: the selected picture large above one row of thumbnails, with previous/next and rotate buttons; rotating saves the picture in its own format (GDI+) | always |
| `dlls/shell32` (`openwith.c`, new; `dialogs.c`, `shlexec.c` stubs removed) | Open With dialog (`SHOpenWithDialog`, `OpenAs_RunDLL`), ReactOS-based: programs from `HKCR\Applications` (FriendlyAppName or version FileDescription), recommended from the type's open command, OpenWithList and OpenWithProgids; "Always use" sets the type's default. The item menu of one file has Open With ▸ (or Open With... when nothing else is recommended) | always |
| `loader/wine.inf.in` (file types) | `Folder\ShellNew`, Bitmap Image (`.bmp` → `Paint.Picture`, opened by mspaint) and Rich Text ShellNew entries; `HideFileExt=1` (no-clobber) as on Windows XP | prefix install/update |
| `programs/iexplore/iexplore.inf` | CLSID_Internet gets its display name "Internet Explorer" (Windows' default value); Wine had none | always |
| `loader/wine.inf.in` | file-type associations (.txt/.bat/.cmd/.log, folder open command); `HKCR\Applications` Notepad, Paint, WordPad and OpenWithList entries for .txt/.bmp/.rtf; the Windows icons of text, configuration, setup and batch files (shell32 -152, -151, -153) | always |
| `programs/control/control.c` | `printers` opens the Printers folder; no argument opens the Control Panel folder in Explorer like Windows (Wine's own Control Panel window only if that fails) | always |
| `programs/shell32`-visible: none | Run dialog placement is done by explorer (CBT hook), not by shell32 | - |
| `dlls/shell32` (`dialogs.c`, `classes.c`; Wine `042fc59aab4` and `68ab2d5dab3` on `1660e1d1`, the fork's branch `claude/run-dialog` (with `1d6c6a65acf` below), in `development` since `5ec3c009` (2026-11-14), which `claude/vintner-boot-integration` pins) | Run runs a program with its parameters, as XP's (`control sysdm.cpl,,3`, `notepad %USERPROFILE%\x.txt`): the line as one name first (a file, a folder, a URL, a program path with spaces); if nothing has that name, the program at its start (a quoted name, or the shortest start found in the directory or on the path, with or without .exe) with the rest as its parameters, environment strings expanded, as Windows' ShellExecCmdLine; otherwise the first try's error is shown, with ShellExecuteEx's own text, and nothing is run twice. A class with no default verb and no `open` uses the first verb under its `shell` key, as Windows 2000 and later, so a `.cpl` file opens (cplfile's `cplopen`); Wine took the class's first key (`shell` or `DefaultIcon`) and found no command | always |
| `dlls/shell32` (`shlexec.c`: `dde_connect`, `execute_from_key`; Wine `1d6c6a65acf`, branch `claude/run-dialog`, 2026-11-13) | Opening a folder (Run, a program, a shortcut) no longer reports "DDE failure." once the folder is open. The folder class's open verb has a `ddeexec` for "Folders", whose conversation shell32's DDE server does not take (no `topic` is registered, so the client asks for "System"); ShellExecute then starts the verb's command, `explorer.exe "%1"`, which opens the folder, and returned `SE_ERR_DDEFAIL` when it still could not connect. When the command that started the application carried the file (`%1`, `%l`, `%L`), that launch's result is returned; a command without the file still reports the failure | always |
| `loader/wine.inf.in` | `.msc` files open with `mmc.exe` (`MSCFile`); new `[MscFiles]` copies `devmgmt.msc`, `gpedit.msc`, `secpol.msc` and `compmgmt.msc` (data files of `programs/mmc`) into system32 | always |
| `dlls/ntdll` (`unixlib.h`, `loader.c`, `ntdll.spec`, `unix/unix_private.h`, `unix/loader.c`, `unix/file.c`) | `wine_create_symlink` internal unix call with target canonicalization (`realpath`) to support fake DLL symlinks; client-side copy-on-write symlink break (`check_cow_break_symlink`) in `NtCreateFile` gated on Wine DLL directories (`is_in_wine_dll_dirs`) resolving relative symlink targets against the link directory for data writes, truncate, overwrite, or supersede, and adding `S_IWGRP` to the replacement file mode when `S_IWUSR` is set on the target so POSIX default ACLs in shared machine roots retain group write access | internal call / writes to built-in DLL symlinks |
| `dlls/setupapi` (`fakedll.c`) | symlinked fake DLL generation replacing copied fake DLLs with symlinks to Wine's installation tree while preserving native DLLs and WinSxS assemblies; WOW64 path redirection in `get_real_link_dest()` | `WINELINKFAKEDLLS=1` env var or `HKLM\Software\Wine\LinkFakeDlls` (DWORD 1) |
| `server/fd.c` | leaf symlink preservation in `dup_fd_name` / `open_fd()`: ensures `fd->unix_name` retains the leaf symbolic link when opening a symlink, so closing with `FILE_DELETE_ON_CLOSE` unlinks the link rather than the package target | symlinks opened with delete-on-close |
| `loader/wine.inf.in`, `programs/wineboot/wineboot.c` | `[UserInstall]` section (`UserRegisterDlls` for `shell32.dll`, `UserRegistry` for 19 per-user `HKCU` settings, and `ThemeManager`) in `wine.inf.in`; when `C:\windows` is a reparse point (`FILE_ATTRIBUTE_REPARSE_POINT`) pointing to a shared machine root, `update_wineprefix()` runs only `[UserInstall]` and `update_user_profile()` so per-user `wineboot --init` / `wineboot -u` skips machine-level DLL creation and `HKLM` device installation | only when `C:\windows` has `FILE_ATTRIBUTE_REPARSE_POINT` |
| `server/registry.c` | **Removed by R4c (2026-11-23; the entry at the top): no server but session 0 writes a machine hive any more.** Phase S3 shared machine hive handling: (1) `save_branch()` checks target write permissions (`EACCES`/`EROFS`), clearing dirty state, resetting `mod_seq` and freeing tombstones, returning success without modifying the file or replacing symlinks (Option a1 in-memory writes for limited users); (2) saves to temporary `reg<pid><count>.tmp` in target hive's directory, fsyncs, and executes atomic `rename()` over realpath target; (3) Administrator merge-on-save under `flock(LOCK_EX)` on `<target_dir>/.reg.lock` replaying session dirty keys/values (`mod_seq > 0`) and tombstones (`reg_tombstone` deleted nodes) onto on-disk hive base loaded into `tmp_root` without resurrecting deleted keys; (4) resets branch `mod_seq` and frees tombstones after each successful save so past mutations are not replayed indefinitely; (5) limits per-session filtering and merge strictly to branches loaded as symbolic links into the shared machine root (`info->is_shared_machine`), preserving stock Wine behavior for ordinary unlinked prefixes; (6) limits `OBJ_OPENLINK` in `create_key_recursive()` strictly to merge operations (`in_merge`) | shared machine registry hives (`system.reg`, `userdef.reg`) |
| `dlls/advapi32/security.c` (`SetNamedSecurityInfoW`, `GetNamedSecurityInfoW`), `dlls/advapi32/tests/security.c` | an object is opened with `WRITE_OWNER` (set) or `READ_CONTROL` (get) also when only `LABEL_SECURITY_INFORMATION` is asked for, as Windows does; stock Wine asked for those rights only for the owner, group and DACL, so setting a label failed with `ERROR_ACCESS_DENIED` (the server's `set_security_object` needs `WRITE_OWNER` for a label). Chromium's AppContainer profile creation calls `SetNamedSecurityInfoW(dir, SE_FILE_OBJECT, DACL \| LABEL \| UNPROTECTED_DACL)` on its profile directory; in a prefix without the AppContainer registration that failed, Chromium rolled the profile back and restarted the network service without its sandbox, and the fixture page never reached the network stack. New conformance test `test_named_security_info_label` fails without the change (x86_64 and i386); Wine keeps no label on files, so the read-back is `todo_wine`; see `docs/CHROMIUM_APPCONTAINER_LABEL_20261101.md` | always (bug fix; upstream master has the same conditions) |

## D2 compositor effects and capture

- `dlls/winex11.drv/window.c`, `x11drv.h`: a private `_WEX_DROPSHADOW` CARDINAL on class-shadow windows carries
  `SPI_GETDROPSHADOW` to the compositor at creation/show. Explorer's out-of-context hook cannot reliably read another
  process's XID. The hint is only written when `_NET_WM_CM_S<screen>` has an owner; no input/shape/rendering changes
  without one. The shared internal `X11DRV_has_compositor` queries ownership on the actual display's default screen.
- `dlls/user32/win.c`: `AnimateWindow(AW_BLEND)` steps temporary `WS_EX_LAYERED` uniform alpha at roughly 16 ms
  intervals for `dwTime`, then restores the layered bit/attributes and the requested visibility. As allowed by the
  D2 spec this path runs without an X11 selection query in user32; intermediate alpha is visible only with a
  compositor (Wine's X11 driver only publishes opacity otherwise). Other animation flags retain the partial-stub
  behavior. Existing per-pixel layered windows fall back to immediate show/hide to preserve their bitmap; uniform
  alpha and color-key layered windows retain their attributes. Automatic popup menu fades are deferred: win32u's
  `show_popup` cannot call user32's `AnimateWindow`, and a shared fade/compositor gate would broaden the stock change.
- `dlls/winex11.drv/bitblt.c`: direct `X11DRV_StretchBlt` source copies and `X11DRV_GetImage` readback substitute the
  real X root for a virtual-desktop source drawable and add its root offset to the source DC rectangle. Gate:
  source equals Wine's `root_window`, that window differs from `DefaultRootWindow`, and `_NET_WM_CM_S<screen>` has
  an owner at read time. The DC is copied locally; destination rendering/GCs and ordinary window reads stay as before.
  `dlls/winex11.drv/xrender.c`: under the same gate, scaling/format conversions fall back to that core path (and GDI
  image readback if needed), avoiding a cached desktop picture that lacks redirected children. Ownership is queried
  per read, so already-open screen DCs recover immediately after composition is disabled.

## Backported from upstream Wine (drop when rebasing past them)

| Upstream | Change |
|---|---|
| MR !12231 (merged 2026-10-08) | `dlls/user32/lstr.c`: `CharToOemBuffW` wrote more bytes than asked for with a multi-byte OEM code page (UTF-8); untranslatable characters become `_` |
| MR !7746 (open upstream when taken) | `dlls/shell32/shfldr_fs.c`, `shfldr_desktop.c`: sizes of files of 4 GiB and more (the pidl keeps only 32 bits); checked in Explorer's Details view |
| `3de138d3d3` (wine-mirror/wine, 2026-10-29) | `dlls/ntdll/unix/virtual.c`: `map_anon_area()` helper; the first thread's data block is allocated aligned to the 64 KB signal stack size (`08889af3` left it page-aligned, so the signal handlers of the main thread read a wrong `thread_data` and a suspended thread never delivered its context; Chromium's sampler then hung); see `docs/CHROMIUM_FIRST_THREAD_DATA_ALIGNMENT_20261101.md` |
| `9f4469dbfb` (wine-mirror/wine, 2026-10-29) | `dlls/wow64/wow64_private.h`: `token_user_32to64()`, `token_owner_32to64()`, `token_primary_group_32to64()` and `token_default_dacl_32to64()` return NULL for a NULL 32-bit pointer; these are optional `NtCreateToken` parameters, and a 32-bit caller that left one out crashed in wow64 (the i386 `test_NtCreateToken` cases failed with `STATUS_ACCESS_VIOLATION`) |

## Reverted (were changed earlier, now stock again)
- `dlls/comctl32/monthcal.c` (today-circle removal): timedate.cpl now creates its calendar with
  `MCS_NOTODAY | MCS_NOTODAYCIRCLE`, which is what the XP applet looks like.
- `include/commctrl.h`, `include/prsht.h` (`SNDMSG` redefinition).
- `dlls/ntdll/unix/sync.c` (`NtSetSystemTime` running `sudo date`): clock changes go through the applet's elevation
  prompt only.
- `dlls/shell32/dialogs.c` (Run dialog placement).

## Token Security, Elevation & Chromium Compatibility (gemini/token-security)
- `include/winnt.h`: Added definition for `SECURITY_CAPABILITIES`.
- `dlls/kernelbase/process.c`: Added attribute length check for `PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES`; zeroed output buffer in `GetProcessMitigationPolicy` stub.
- `server/protocol.def`:
  - Extended `filter_token` with `disable_sids_size` and VARARG `restrict_sids`.
  - Added request `create_lowbox_token` with `package_sid` and `capabilities`.
  - Extended `get_token_groups` with `which_groups` selector (0=groups, 1=restricted SIDs).
  - Added request `set_token_integrity_level`.
  - Extended `get_token_info` reply with `integrity_rid`, `is_app_container`, `is_restricted`.
- `server/token.c`:
  - Added `integrity_rid`, `restricted_sids`, `app_container`, and `capabilities` to `struct token`.
  - Implemented token filtering flags `DISABLE_MAX_PRIVILEGE`, `LUA_TOKEN`, and restricting SIDs storage.
  - Implemented `create_lowbox_token` handler setting AppContainer SID, Low integrity (`0x1000`), and capabilities.
  - Implemented `set_token_integrity_level` handler for setting token integrity labels.
  - Implemented restricting SID intersection check in `token_access_check`.
  - Implemented Mandatory Integrity Check (`SYSTEM_MANDATORY_LABEL_NO_WRITE_UP`, `NO_READ_UP`, `NO_EXECUTE_UP`) in `token_access_check` and `check_object_access`.
- `dlls/ntdll/unix/security.c`:
  - Implemented `NtCreateLowBoxToken` wineserver call.
  - Extended `NtFilterToken` passing `restrict_sids` and `disable_sids_size`.
  - Implemented `NtSetInformationToken(TokenIntegrityLevel)`.
  - Implemented `NtQueryInformationToken` for `TokenIntegrityLevel`, `TokenAppContainerSid`, `TokenIsAppContainer`, `TokenIsRestricted`, `TokenHasRestrictions`, and `TokenRestrictedSids`.
- `dlls/wow64/security.c`: Added WOW64 thunks for `NtCreateLowBoxToken` and 32-bit queries for `TokenIsRestricted`, `TokenHasRestrictions`, `TokenRestrictedSids`, and `TokenAppContainerSid`.
- `dlls/kernelbase/process.c`:
  - Added `is_elevation_required(HANDLE token, const WCHAR *filename)`: checks PE manifest runlevel (`RunlevelInformationInActivationContext`). If `requireAdministrator` (or `highestAvailable` on limited token) and elevation helper is configured in `HKLM\Software\Wine\Elevation\Helper`, `CreateProcessInternalW` fails with `STATUS_ELEVATION_REQUIRED` (`ERROR_ELEVATION_REQUIRED` / 740).
- `dlls/ntdll/loader.c`:
  - Added `is_elevation_helper_configured()`: prevents silent in-process token elevation (`elevate_token()`) when helper is configured, maintaining stock behavior when unconfigured.
- `dlls/shell32/shlexec.c`:
  - Added `get_elevation_helper()` and `run_elevation_helper()`: invokes configured helper on verb `"runas"` or upon `ERROR_ELEVATION_REQUIRED`.
  - On helper approval (exit 0), spawns elevated process with `CreateProcessAsUserW(get_admin_token(), ...)` and returns genuine `hProcess`.
  - On helper refusal or cancellation (exit non-zero), sets `GetLastError() = ERROR_CANCELLED` (1223) and returns `SE_ERR_ACCESSDENIED`.
  - Handles working directory normalization, quoted helpers with arguments, and token closing safely.
- `dlls/shell32/tests/shlexec.c`:
  - Added `test_elevation()`: tests stock unprompted behavior, direct `CreateProcess` 740 failure with `requireAdministrator` manifest, `ShellExecuteEx` approval with genuine `hProcess`, `runas` approval, `ShellExecuteEx` cancellation with `ERROR_CANCELLED` (1223) and `hProcess == NULL`, and registry rollback.
- `programs/consent/`:
  - User Account Control Consent Dialog (`consent.exe`), resource script, 4-quadrant golden shield graphics, Authenticode verification, consent and credentials modes with automated test overrides (`WINE_CONSENT_AUTO_APPROVE` / `WINE_CONSENT_AUTO_DENY`).
- `include/winnt.h`:
  - Added `CLAIM_SECURITY_ATTRIBUTES_INFORMATION` structure definition for token security attribute queries.
- `dlls/ntdll/unix/security.c`:
  - Implemented `TokenUserClaimAttributes` (33) and `TokenSecurityAttributes` (39) returning valid empty claim blocks (`Version = 1, AttributeCount = 0`). Updated `info_len` table.
- `dlls/wow64/security.c`:
  - Implemented 32-bit thunking in `wow64_NtQueryInformationToken` for `TokenUserClaimAttributes` and `TokenSecurityAttributes` (12-byte layout).
- `dlls/advapi32/security.c`:
  - Handled `REVOKE_ACCESS` in `SetEntriesInAclW` first pass to cleanly remove matching ACEs without error.
- `dlls/advapi32/tests/security.c`:
  - Added unit tests `test_claim_security_attributes` and `test_revoke_access_acl` (3,665 tests passing, 0 failures).
- `dlls/kernelbase/process.c`:
  - Supported `PROC_THREAD_ATTRIBUTE_COMPONENT_FILTER` (26), `PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY` (15), `PROC_THREAD_ATTRIBUTE_DESKTOP_APP_POLICY` (18), `PROC_THREAD_ATTRIBUTE_MITIGATION_AUDIT_POLICY` (24), and `PROC_THREAD_ATTRIBUTE_WIN32K_FILTER` (16) in `validate_proc_thread_attribute` and `CreateProcessInternalW`.
  - Silenced `GetProcessMitigationPolicy` stub logging to TRACE.
- `server/protocol.def`:
  - Added `@REQ(get_process_handle_table)` with `count` reply field.
  - Added `@REQ(get_thread_page_priority)` and `@REQ(set_thread_page_priority)`.
- `server/handle.c`:
  - Implemented `DECL_HANDLER(get_process_handle_table)`: queries handle table, validates buffer capacity, sets `STATUS_INFO_LENGTH_MISMATCH` with required length on undersized buffers.
- `server/thread.h`, `server/thread.c`:
  - Added `page_priority` in `struct thread` (default 5).
  - Implemented `DECL_HANDLER(get_thread_page_priority)` and `DECL_HANDLER(set_thread_page_priority)` enforcing priority range 0..5 and `THREAD_SET_LIMITED_INFORMATION` access checks.
- `server/token.c`:
  - Implemented two-pass DACL evaluation in `token_access_check`: Pass 1 checks user and group SIDs; Pass 2 checks restricting SIDs in DACL order, honoring `ACCESS_DENIED_ACE_TYPE` before allow ACEs.
  - Implemented strict intersection semantics in `filter_token`: intersecting existing restrictions with new restrictions, retaining `null_sid` (`S-1-0-0`) on disjoint sets.
  - Wired LowBox AppContainer package and capability SID checks in `token_sid_present`.
- `dlls/kernelbase/process.c`:
  - Wired `PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES` in `CreateProcessInternalW` to create lowbox tokens via `NtCreateLowBoxToken` and assign them to child processes.
- `dlls/ntdll/unix/process.c`:
  - Handled `ProcessHandleTable` (58) in `NtQueryInformationProcess`, querying `server_get_process_handle_table` and setting required buffer length on `STATUS_INFO_LENGTH_MISMATCH`.
- `dlls/ntdll/unix/thread.c`:
  - Implemented `ThreadPagePriority` (24) query and set in `NtQueryInformationThread` and `NtSetInformationThread` via wineserver requests.
- `dlls/advapi32/tests/security.c`:
  - Added unit tests for Case C deny on restricting SIDs in `test_restricted_token_access_check`, and `test_restricted_sid_intersection` (3,692 tests passing, 0 failures on x86_64 and WOW64).
- `dlls/ntdll/tests/info.c`:
  - Enhanced unit tests `test_process_handle_table` and `test_thread_page_priority` (2,798 64-bit and 2,729 WOW64 tests passing, 0 failures).
- `dlls/shell32/shlexec.c`:
  - Added 30-second bounded wait in `run_elevation_helper` with `TerminateProcess(pi.hProcess, 1223)` on timeout.
- `programs/consent/consent.c`:
  - Removed `WINE_CONSENT_AUTO_APPROVE` and `WINE_CONSENT_AUTO_DENY` environment bypasses.
  - Implemented genuine PAM shadow password verification via `/sbin/unix_chkpwd <username> nullok`.
    (Historical, removed: consent.exe no longer checks passwords; see docs/ELEVATION.md. The
    current path is the S7 PAM worker, which calls `pam_authenticate` with
    `PAM_DISALLOW_NULL_AUTHTOK`, so an account without a password never authenticates.)
  - Added root-only opt-in fixture `/etc/wineexplorer/test-elevation.conf`.
- `dlls/shell32/shell32_main.c`, `shellpath.c`, `shell32_main.h` (always): `DllInstall(TRUE, L"U")` (was a stub) does the per-user setup, as Windows' Active Setup does at first logon (`regsvr32 /s /n /i:U shell32.dll`): `_SHRegisterUserShellFolders(FALSE)` (HKCU, creates the user's folders) and `create_extra_folders(TRUE)` (TEMP/TMP, Temp, Themes, AccountPictures, Screenshots; not the COMMON_APPDATA step). It writes no HKLM, so it works when the elevation helper denies machine writes, where `DllRegisterServer` stops at its first HKLM write and never creates the folders. `DllRegisterServer` and other `DllInstall` arguments are unchanged.

## License headers

`wexhost` now also provides `WexAppsList` / `WexAppsLaunch` through runtime-loaded GIO. `apps.c` handles freedesktop discovery and launching with the shell's Wine variables removed; both Start menu styles expose the entries. The X11 WM checks its running state under the connection lock so requests arriving during shutdown cannot use the closed connection. These are project additions, not changes to Proton or a shared prefix.

Native focus adds `WexWmFocus`, current-focus validation for queued X events, and foreground-event synchronization. Explorer attaches the old foreground thread to its own input queue so Wine's detach operation does not recreate Explorer's queue and discard its active window/input time. Alt+Tab defers completion until after the keyboard hook. These fixes stay in Explorer and `wexhost`; the diagnostic X11-driver experiments were removed.

Rounded captions add `user_api_hook.pSetWindowRgn`, with the default user32 callback forwarding to `NtUserSetWindowRgn` and uxtheme tracking explicit application regions. The theme renderer combines the caption's transparent background region with its body, avoids recursive region repainting, and clears only its own region when styles are disabled. Start menu bitmap callbacks and its theme-derived panel shape stay in Explorer; ordinary application menu bitmaps retain upstream Wine behavior. See [THEMES.md](THEMES.md) for verification and references.
The project is GPL-2.0-or-later as a whole (see `LICENSE.md`). New project files carry the GPL-2.0-or-later header (`scripts/add-license.py` adds it to anything missing it); older project files keep their LGPL-2.1-or-later header, which is compatible.
Modified Wine files keep their original header. ReactOS-derived programs keep theirs:
- `programs/calc` - ReactOS Calc, LGPL-2.1+ (header in each file); `copying.txt` is the GPL text shipped with it.
- `programs/wmplayer` - ReactOS mplay32 (ReactOS license: GPL-2.0-or-later).
- `programs/explorer/alttab.c` - ReactOS-derived Alt+Tab implementation; retains its GPL-2.0-or-later header and attribution.
- `dlls/ntoskrnl.exe` - stock Wine.

## Themed non-client frame (visual phase)
- `include/ntuser.h`, `include/winuser.h`: new `DrawNonClientFrame` user32 callback, `struct draw_non_client_frame_params`,
  `user_api_hook.pNonClientFrameDraw` and `NCFRAME_*` flags.
- `dlls/win32u/defwnd.c`: `nc_paint` and the caption-button redraws ask the hook first; if it draws, only the rectangle is advanced.
- `dlls/user32/{user_main.c,hook.c,nonclient.c,user_private.h}`, `dlls/wow64win/user.c`: callback plumbing and default (declines).
- `dlls/uxtheme/{window.c,system.c,uxthemedll.h}`: `UXTHEME_NonClientFrameDraw` draws `Window` caption, frame and buttons from the active msstyles.
- `dlls/uxtheme/window.c`: the themed caption title takes its colour and shadow from the restored caption part (`WP_CAPTION`/`WP_SMALLCAPTION`) when the maximized part lacks those properties; the open style defines them only on the restored part, so a maximized title was drawn white on white.
- `dlls/uxtheme/{window.c,system.c,uxthemedll.h}`: the themed frame draws classic when the application cleared `STAP_ALLOW_NONCLIENT` (`SetThemeAppProperties`) and opens its theme through `UXTHEME_OpenNonClientTheme`; `OpenThemeData` returns no theme when `STAP_ALLOW_CONTROLS` is cleared, as on Windows (stock Wine ignored both). Used by GUI-mode setup for XP's classic look.

## Explorer window (file browser)
- `dlls/shell32/shell32.rc`: shell view column titles "File"/"Modified" are now "Name"/"Date Modified" (Windows wording).
- `programs/explorer/explorer.c`: window class is `CabinetWClass`; the window chrome moved to `browser_ui.c` (menu bar, Standard
  Buttons, Address bar with Go, activity logo, status bar) and `browser_taskpane.c` (File and Folder Tasks / Other Places /
  Details, drawn with the ExplorerBar class).  Toolbar and logo pictures come from ReactOS browseui (`res_browser/`).

## Menu accelerator underlines (Windows XP behavior)

* `dlls/user32/text.c`: `DrawText` honors `DT_HIDEPREFIX` (the `&` is removed, the letter is not underlined).
* `dlls/win32u/menu.c`: menus hide the accelerator underlines until a key is used while the menu is open (or
  `SPI_GETKEYBOARDCUES` is set), like Windows XP; menu items with a 32 pixel picture are exactly as high as the
  picture (the classic Start menu).

| `dlls/wexhost` (`unixlib.c`), `include/wexhost.h` | WEX_POWER_LOGOFF (login1 TerminateSession of our session) and WEX_POWER_SWITCHUSER (GDM CreateTransientDisplay) | always |

## Chromium token reconciliation candidate (2026-10-31, unaccepted)

Wine topic `f2e67abe` changes only `server/token.c`, above `ce87bac0`:

- AppContainer SID matching recognizes AllApplicationPackages.
- The generated token default DACL uses the actual user SID, not Domain Users.
- The NULL-descriptor `token_duplicate` branch copies the source object's
  whole owner/group/DACL/SACL. This part conflicts with upstream
  `test_token_security_descriptor` and the native default-descriptor contract;
  Wine `e1a90b94` removes this candidate behavior, restoring `token_duplicate`
  exactly to `ce87bac0`, including independent source integrity-label
  propagation whether or not an explicit descriptor is supplied.

These are topic candidates, not a production Wine pin or a confirmed Chromium
fix. After guest recovery, the corrected Mojo probe passes all three modes
at mask `0x88` on x64 and x86 with the candidate; the baseline still fails
both sandboxed modes. See
[the continuation and raw evidence](CHROMIUM_MOJO_0X88_CONTINUATION_20261031.md).
The native descriptor oracle further distinguishes the token's integrity
state from an explicitly supplied object label; the baseline rollback is not
full descriptor conformance.

The subsequent public-duplication correction changes
`server/{token.c,security.h,process.c,named_pipe.c}`: an explicit public/internal
flag limits creator-default descriptor initialization to public token
duplication. An explicit object mandatory label is preserved; an omitted
label derives from source token integrity state rather than the source object
label. Omitted object defaults no longer leak the source token default DACL.
Allocation and descriptor-setting failures release the duplicate and propagate
failure. Internal filter, lowbox, process and named-pipe callers retain the
prior label behavior; no access-check exemptions or restrictions are removed.

Matched guest x64/x86 each pass all 114 named native-backed descriptor
assertions and all three Mojo modes with server SHA-256
`196f24db0bfd402bc5656dc6be09a9d5baf82f863eeedd9596f9f3f78160a800`.
This establishes the focused public contract, not every effective-creator
context or internal assignment contract, nor actual Chromium/Edge acceptance.

## Temporary opt-in pipe diagnostics (2026-10-31)

Wine `2ab3949a` adds the `wex_mojo` channel in
`dlls/kernelbase/{file.c,sync.c}`. It records named-pipe creation and pipe-only
file opens, parameters, returned NT status and defined output handles. It
changes no API result, descriptor, access mask or policy; the prefix test is
disabled unless the channel is enabled. This avoids the full file/sync
trace's measured startup log-quota overrun. Both kernelbase architectures
build without new warnings and the instrumented guest passes the six
x64/x86 startup, Mojo and descriptor programs. This is diagnostic code, not
a browser connection fix; the r12 observation stopped at an earlier
pre-logging boundary and does not establish Chromium or Edge acceptance.

## Temporary opt-in process mapping diagnostics (2026-11-01)

Wine `65f8cc3a` adds the `wex_process` channel to
`dlls/ntdll/unix/server.c`. After process/thread server initialization it
records Windows PID/TID and Unix PID/TID; no process, token, signal or access
semantics change. Only the Unix ntdll module is overlaid on the preserved
corrected WoW64 runtime. The r14 observer binds the native-held browser ID
to these records and verifies live thread command lines and thread groups,
without relying on `/proc/<leader>/environ`. The same instrumented runtime
passes all six x64/x86 startup, Mojo and descriptor programs. This resolves
diagnostic identity, not the browser stall or Chromium/Edge acceptance.

## Temporary opt-in pending wait diagnostics (2026-11-01)

Wine `b737f525` adds the `wex_wait` channel in
`dlls/ntdll/unix/{server.c,thread.c}`. It records pending-select cookies,
operation/size/flags/timeout, context presence and the first handle, the
returned status, and pending/resumed context handles. It changes no wait,
signal, process, token or access semantics. Only Unix `ntdll.so` is overlaid
on the corrected WoW64 runtime; both PE architectures and server are unchanged.
The r15 trace exercises these markers and all six x64/x86 startup, Mojo and
descriptor programs pass afterward. Its root observer aborts at five seconds
with an unknown original stderr cause, so it is not a completed browser
observation or a connection fix. Subsequent visual r16/r17 checks use the
original corrected runtime without this overlay.

## Temporary opt-in exception-boundary diagnostics (2026-11-01)

Wine `29e2853b` adds `wex_exception` in `dlls/ntdll/unix/virtual.c`.
It logs only the guaranteed-stack overflow transition and terminal
exception-frame allocation below the hard floor. Records include effective
and TEB stack guarantee, bounds, exception code/flags/address, original stack
pointer and requested allocation size. No allocation, protection, exception,
stack sizing or termination semantics change. Only Unix ntdll is overlaid;
the original PE modules of both architectures and corrected server remain
unchanged. The r30 runtime passes all six x64/x86 startup, Mojo and descriptor
programs. Its browser trace reproduces the overflow with an 8,192-byte effective
guarantee, zero TEB-requested guarantee and a terminal access violation, but
does not identify the initiating fault or a justified semantic fix.

Wine `ccebeff5` extends this temporary `wex_exception` instrumentation in
`dlls/ntdll/unix/signal_x86_64.c` and `virtual.c`: for stack-overflow and
access-violation dispatch it records exception parameters, access type and
fault address, and it marks entry to the suspend-signal branch with no TEB.
These traces do not change exception, signal, stack or wait behavior. r35
overlays only Unix `ntdll.so`; all six x64/x86 regressions pass, and the
captured no-TEB signal is from a different Wine process than the later
stack-overflow/AV trace. No semantic fix or Chromium acceptance is claimed.
See `CHROMIUM_MOJO_0X88_CONTINUATION_20261031.md`.

## Per-image page-aligned PE section cache for FileAlignment 0x200 DLLs (2026-11-01)

`dlls/ntdll/unix/virtual.c`: when `map_image_into_view` maps a non-shared PE section whose sector-rounded
raw file offset is not host-page aligned (Chromium, Edge and Electron DLLs linked with `FileAlignment` 0x200),
copy the section once into a per-image cache file under `<config_dir>/pe_section_cache` and `mmap` that file
`MAP_PRIVATE` instead of falling back in `map_file_into_view` to `mprotect` plus `pread` into private anonymous
memory. Untouched code and read-only pages are then shared through the page cache across processes, while
relocations and writable-copy sections stay copy-on-write. Cache files are keyed by `st_dev`, `st_ino`,
`st_size`, `st_mtim` and `st_ctim` (nanoseconds) plus a 64-bit digest of the unaligned section layout, written to
a temporary file and published with `rename()`, created under an advisory `flock` so concurrent first loads do
not each write the file, and pruned oldest-first to a 4 GiB cap (`WINE_PE_CACHE_MAX_MB` overrides). Aligned
sections, removable media and any cache or `mmap` failure fall back unchanged to `pread`. `TRACE_(module)` logs
cache hits and misses. Measured with Edge 156 (8 renderers): 5.9 GB to 3.9 GB PSS without touching the DLL. See
`EDGE_DEVELOPMENT_RUN_20261101.md` and the planned system service in `PREFETCH_SERVICE.md`.

## EmptyWorkingSet pages out the process's private memory (2026-11-01)

`dlls/kernelbase/process.c`: `SetProcessWorkingSetSizeEx` was a stub returning `TRUE`; it now passes the sizes to
`NtSetInformationProcess( ProcessQuotaLimits )`. `dlls/ntdll/unix/process.c`: that class is implemented for set:
`(SIZE_T)-1, (SIZE_T)-1` on the current process (`EmptyWorkingSet`) calls the new `virtual_trim_working_set()`
(`dlls/ntdll/unix/virtual.c`), which walks the per-page commitment of each private anonymous view (so reserve-then-commit
memory counts) and applies `MADV_PAGEOUT` to the committed pages; any other limits
are accepted and ignored, as before. `dlls/wow64/process.c` thunks the 32-bit `QUOTA_LIMITS`. Without swap the
call changes nothing; with swap or zram the pages are compressed or written out and fault back intact. Measured
with zram swap: 270 MB resident to 8 MB (64-bit) and 141 MB to 10 MB (32-bit), content intact after re-touch.

## PE images fetched from the wexprefetchd service (2026-11-01)

`dlls/ntdll/unix/virtual.c`: before falling back to the in-process cache described above, `map_image_into_view` now
asks the `wexprefetchd` service (`docs/PREFETCH_SERVICE.md`, `src/wexprefetchd/protocol.h`) for a page-aligned "flat
image" of any image that has a section whose sector-rounded file offset is not page aligned
(`pe_has_unaligned_sections`, the same test the section loop uses). `open_prefetch_image` connects to
`/run/wineexplorer/prefetch.sock` (`WINE_PREFETCH_SOCKET` overrides it), sends the already-open PE file as an
`SCM_RIGHTS` descriptor and never a path, and receives a read-only descriptor to a sparse file holding each section's
bytes at its RVA; the section is then mapped `MAP_PRIVATE` at that offset with the existing `map_pe_cache_section`. The
call has 15 s socket timeouts, retries `connect`, `sendmsg` and `recvmsg` on `EINTR` (Wine signals its threads constantly
and a socket with a timeout is not restarted after a signal), takes ownership of every descriptor that arrives so none can
leak, validates the reply (magic, version, status, layout, exactly one descriptor, regular file at least `image_size`
long, at most 1 GiB), and remembers per process that no service exists after the first `ENOENT`, `ECONNREFUSED` or
`EACCES`. Any failure falls through to the in-process cache and then to `pread`; `WINE_PE_CACHE=0` disables both cache
tiers. `TRACE_(module)` logs each image served by the service. A cache descriptor is used only if a page of it can be
mapped executable (`fd_maps_exec`), so a `noexec` filesystem falls back to `pread` instead of leaving code without
execute permission; the socket flags are guarded for systems without `SOCK_CLOEXEC` and `MSG_CMSG_CLOEXEC`.

## Client-side readahead of the previous run's private files (2026-11-02)

`dlls/ntdll/unix/virtual.c`: when a `wexprefetchd` reply to `open_prefetch_image` has `WEXPF_HINT_TRACE` set (new `hints`
byte in the reply padding, ignored by older clients), the process sends one `WEXPF_OP_GET_TRACE` request, receives the
NUL-separated paths the service could not open itself, opens each with the process's own rights (at most 64 files and
512 MB) and calls `posix_fadvise(POSIX_FADV_WILLNEED)` (`fetch_prefetch_trace`). Failures are ignored; it happens at most
once per process, after the image reply. See `docs/PREFETCH_SERVICE.md`.

## explorer switches to the desktop it creates (2026-11-02)

`programs/explorer/desktop.c`: after `CreateDesktopW` and `SetThreadDesktop` for `/desktop=NAME` (virtual or root
desktop), explorer calls `SwitchDesktop`. The fork's secure-desktop rules (server `send_hardware_message`) accept hardware
input only on the input desktop and no longer let a host event move it, so without this call the installer's Setup and
OOBE (`explorer /desktop=Setup`, `/desktop=OOBE`) drew their pages but got no mouse or keyboard input. Found by the first
fresh install of an ISO built on Wine 11.21; the same OOBE responded on the 11.19 runtime and not on the bare 11.21 merge.

## dwmapi: state, thumbnails, colorization and the missing exports (2026-11-02)

`dlls/dwmapi/dwmapi_main.c`, `dwmapi.spec`, `Makefile.in` (imports gdi32, advapi32), `include/dwmapi.h`, `dlls/dwmapi/tests/dwmapi.c`.
Follows the behaviour measured on Windows 11 (`scripts/dwmapi-probe.c`, `docs/DWMAPI_BEHAVIOR.md`): a process-local table of
per-window attributes (write-only attributes read back `E_INVALIDARG`, computed ones such as `CLOAKED`, `NCRENDERING_ENABLED`,
`CAPTION_BUTTON_BOUNDS`), a thumbnail table with properties and source size (the visible frame, like
`DWMWA_EXTENDED_FRAME_BOUNDS`), `DwmGetColorizationColor` from the DWM registry values, blur-behind and iconic bitmap argument checks, the exports
`DwmQueryThumbnailSourceSize`, `DwmModifyPreviousDxFrameDuration` and `DwmTransitionOwnedWindow`, `DWM_E_COMPOSITIONDISABLED` for the graphics
stream hint, and composition timing rates as counter frequency over refresh period. Nothing is drawn yet; a DWM service
(`docs/DWM_PLAN.md` 1.0) is to take over the state. The conformance test passes on Windows 11 and on Wine, 32-bit and 64-bit.

## DWM control channel: wineserver endpoint and `ProcessWineDwmChannel` (2026-11-02) — reverted 2026-11-23

**Reverted** by the per-desktop broker pipe (entry "DWM broker over a named pipe", Wine `claude/dwm-pipe`):
- `server/dwm.c` and its six requests are gone, along with the `user.h` fields, the `winstation.c` and `process.c` hooks, `ProcessWineDwmChannel` in ntdll, WoW64 and `winternl.h`, and the two `server/window.c` accessors.
- `window_desktop_denied` is static again.

What this entry described:

New `server/dwm.c` (requests `dwm_connect`, `dwm_get_broker_capability`, `dwm_broker_register`, `dwm_send`, `dwm_recv`, `dwm_reply`),
`include/wine/dwm_protocol.h`, `dlls/dwmapi/dwm_client.c`; small hooks in `server/protocol.def`, `server/user.h` (per-desktop endpoint and
epoch), `server/winstation.c` (init and revoke on desktop destruction), `server/process.c` (clean-up on process exit), `server/window.c`
(two accessors; `window_desktop_denied` made non-static), `dlls/ntdll/unix/process.c` and `dlls/wow64/process.c` (private information class
`ProcessWineDwmChannel` = 1004 on `NtSet/QueryInformationProcess`, the same pattern as `ProcessWineGrantAdminToken`), `include/winternl.h`.
One bounded message channel per desktop between clients and one broker; the server stamps sender, desktop, request id and epoch, so the wire
carries no identity. The broker registers with a one-use capability minted only for the owner of the desktop's top window. Absent broker:
`STATUS_PORT_DISCONNECTED`; messages are capped (size, queue depth 64). Test: `dlls/dwmapi/tests/dwm_channel.c` (skips on Windows).

## explorer starts and supervises the DWM broker (2026-11-02)

`programs/explorer/dwmhost.c` (new), `desktop.c` (`start_dwm_broker()` after the desktop window exists, `stop_dwm_broker()` at exit), `explorer_private.h`,
`Makefile.in`. (Since 2026-11-23, Wine `claude/dwm-pipe`: no capability. dwm.exe is started on the desktop and
creates that desktop's pipe itself, and it ends when explorer exits.) Off unless `HKCU\Software\WineExplorer\Shell\DwmService` is non-zero. The desktop manager mints a one-use broker capability for its desktop
and starts `src/programs/dwm` (`dwm.exe /parent=<pid>`, the capability goes through its stdin) on that desktop; a worker thread restarts it after a crash (250 ms, 1 s, 4 s) and gives up
after three failures in a minute. `dwm.exe` ends when the channel is revoked or explorer exits. No broker is started for Winlogon or other desktops without a manager.

## dwmapi scalar attributes held by the DWM broker (2026-11-02)

`server/dwm.c` (any opcode up to `DWM_OP_LAST` is passed to the broker; the window token is still checked against the sender's desktop),
`include/wine/dwm_protocol.h` (`DWM_OP_SET_ATTR`, `DWM_OP_GET_ATTR`), `dlls/dwmapi/dwm_client.c/.h`, `dlls/dwmapi/dwmapi_main.c`,
`src/programs/dwm/dwm.c`. With a broker, `DwmSetWindowAttribute` also stores the DWORD in the broker and `DwmGetWindowAttribute` reads the broker
first, so another process sees the value. The process-local table stays as a mirror: it answers without a broker and refills a broker that
restarted. Entries of destroyed windows are dropped by a sweep. Not done: checkpoint sections for a setter that exited before a broker restart.
Test: `dlls/dwmapi/tests/dwm_attr.c` via `scripts/dwm-p3-attr-test.sh`.

## dwmapi: `WexDwmpPoll` for the shell's corner bridge (2026-11-02)

`include/wine/dwm_protocol.h` (`DWM_OP_POLL`, `struct dwm_poll_req/dwm_change/dwm_poll_reply`, flags `DWM_POLL_SNAPSHOT`, `DWM_POLL_MORE`),
`dlls/dwmapi/dwm_client.c`, `dwmapi.spec` (private export `WexDwmpPoll`). The broker (`src/programs/dwm/dwm.c`) keeps a revision counter and a
1024-entry change log; a poll returns the changes since a revision, or pages through the whole table when the revision is too old or zero.
The shell (`src/dlls/wexshell/dwm_bridge.c`, started only with `Composition=1` and `DwmService=1`) polls every 250 ms and passes
`DWMWA_WINDOW_CORNER_PREFERENCE` to the X11 compositor (`WexCompositionSetCorner`: ROUND 8 px, ROUNDSMALL 4 px, DEFAULT and DONOTROUND square).
Visual check: `scripts/dwm-corner-visual-probe.c` under the shell (`explorer /desktop=Shell,1024x768 /shell`) on Xvfb, composition on versus off.

## dwmapi: `DwmFlush` and timing info on the compositor's frame clock (2026-11-02)

`include/wine/dwm_protocol.h` (`struct dwm_clock_page`, `DWM_CLOCK_COMPOSED`, object names), `dlls/dwmapi/dwmapi_main.c`, test
`dlls/dwmapi/tests/dwm_clock.c` (and `gdi32` in the test imports). With `Composition=1` the shell (`src/dlls/wexshell/dwm_bridge.c`) creates a
per-desktop page `Local\__wex_dwm_clock_<desktop>` and event `Local\__wex_dwm_frame_<desktop>`; the X11 compositor (`src/dlls/wexhost/compose.c`)
writes the frame count and compose time (QPC) under a sequence lock after each composed frame, and a shell thread pulses the event
(`WexCompositionWaitFrame`; the compositor's Unix thread cannot touch Win32 objects). `DwmFlush` waits for the next composed frame, at most two
refresh periods; `DwmGetCompositionTimingInfo` reports `cFrame`, `cRefresh` and `qpcCompose`. These are composition times, not display times:
`qpcVBlank` stays an estimate until X Present or Wayland presentation feedback (later P6 slices). Without the page, or with
`HKCU\Software\WineExplorer\Shell\DwmFrameClock` = 0, both keep the previous estimate. Tested 47/47 on x86_64 and i386 under the shell on Xvfb.

## dwmapi: live thumbnails through the DWM broker (2026-11-02)

`include/wine/dwm_protocol.h` (`DWM_OP_THUMB_SET/DEL/LIST`, `struct dwm_thumb*`, at most 80 per desktop), `dlls/dwmapi/dwm_client.c/.h`,
`dwmapi_main.c`, `dwmapi.spec` (private `WexDwmpThumbList`), test `dlls/dwmapi/tests/dwm_thumb.c`. The process-local thumbnail table and its
validation stay; `DwmUpdateThumbnailProperties` also sends the merged properties to the broker (`src/programs/dwm/dwm.c`, keyed by connection
and handle, dropped when either window is gone) and `DwmUnregisterThumbnail` removes them. The shell's bridge polls the list and the X11
compositor scales the source window's pixels into the destination (`WexCompositionSetThumbnails`, XRender transform, bilinear). Not done yet:
`fSourceClientAreaOnly` (the whole window is used), minimized sources (no pixels), Wayland. The broker now sweeps every 5 s by elapsed time;
before, the sweep only ran after 5 idle seconds, which the bridge's polling prevented. Visual check: `scripts/dwm-thumbnail-visual-probe.c`.

## dwmapi: live thumbnails held by the broker (2026-11-02)

`src/programs/dwm/dwm.c` (a fixed table of `DWM_THUMB_MAX` entries keyed by (connection epoch, HTHUMBNAIL value), a `thumb_revision`
counter, `DWM_OP_THUMB_SET/DEL/LIST`, and a sweep that drops thumbnails whose dest or src window is gone), `dlls/dwmapi/dwm_client.c/.h`
(`dwm_client_thumb_set/del` and the private export `WexDwmpThumbList`), `dwmapi.spec`, `dlls/dwmapi/dwmapi_main.c` (a successful
`DwmUpdateThumbnailProperties` publishes the merged properties to the broker and `DwmUnregisterThumbnail` deletes them; the broker is
never called while holding `thumbnail_cs`), test `dlls/dwmapi/tests/dwm_thumb.c` (skips without a broker). The protocol in
`include/wine/dwm_protocol.h` is unchanged.

## dwmapi/winex11: glass margins (DwmAlpha) (2026-11-02)

`dlls/dwmapi/dwmapi_main.c`, `dlls/winex11.drv/bitblt.c`, `window.c`, `x11drv.h`, `x11drv_main.c`. With
`HKCU\Software\WineExplorer\Shell\DwmAlpha` non-zero (read once per process), `DwmExtendFrameIntoClientArea`
stores the four margins as window properties (`__wine_dwm_margin_*`, a -1 "sheet of glass" stored as 0x10000)
and `__wine_dwm_alpha`, and removes them for all-zero margins, then sends `SWP_FRAMECHANGED` so
the driver recreates the surface and the client repaints (pixels drawn before the switch carry a forced opaque
alpha); it still returns S_OK for every input. The surface keeps the pixels' own alpha when flushing (`keep_alpha`). The X11 driver selects the ARGB visual for such
windows (and back to the default visual when the margins are removed), avoids reusing a stale surface when the
glass state changes, and publishes the client rectangle and decoded margins on the whole window as
`_WEX_DWM_MARGINS` (CARDINAL, 8 values), refreshed on position changes. The X11 compositor
(`src/dlls/wexhost/compose.c`) paints the margin bands with `PictOpOver` (the alpha shows the desktop) and the
rest with `PictOpSrc`. Off by default; the conformance test (`dlls/dwmapi/tests/dwmapi.c`) is unchanged.
Visual check: `scripts/dwm-glass-visual-probe.c`.

## uxtheme/win32u/user32: opaque modern frames (DwmFrameEffects) (2026-11-02)

`dlls/uxtheme/window.c` (modern caption and frame renderer, owned rectangular window region), `dialog.c`, `system.c`,
`uxthemedll.h` (settings cache reset on WM_SETTINGCHANGE/WM_THEMECHANGED), `dlls/win32u/defwnd.c` (gate cache,
`NCFRAME_DWM_FRAME_EFFECTS` to `draw_themed_nc_frame`, modern hit testing), `dlls/user32/class.c` (keeps uxtheme loaded
for the gate without an active theme), `include/winuser.h` (`NCFRAME_DWM_FRAME_EFFECTS`), test
`dlls/uxtheme/tests/ncframe.c`. With `HKCU\Software\WineExplorer\Shell\DwmFrameEffects` non-zero (default off), captioned
top-level windows get a flat Windows 10/11-style opaque caption: DPI-scaled line glyphs, accent color from the DWM
values, dark mode and caption/text/border colors from `DwmSetWindowAttribute`, tool and maximized variants, matching
hit testing. Gate off: unchanged. ncframe 11 (off) and 31 (on) pass on x86_64 and i386. Visual check:
`scripts/dwm-frame-visual-probe.c`. Known: a one-pixel light strip at the top right of a colored caption.

## dwmapi/winex11/uxtheme: glass frames (DwmAlpha + DwmFrameEffects) (2026-11-02)

`dlls/dwmapi/dwmapi_main.c`, `dlls/winex11.drv/window.c`, `dlls/uxtheme/window.c`. With both gates on,
`DwmExtendFrameIntoClientArea` keeps the window glass even for all-zero margins and sets `__wine_dwm_frame`;
`DwmSetWindowAttribute` with `DWMWA_SYSTEMBACKDROP_TYPE` 2-4 or `DWMWA_MICA_EFFECT` does the same for a window that
has no glass yet (Windows 11 draws the backdrop behind the caption without extended margins). `_WEX_DWM_MARGINS` gets a
9th value, flags, bit 0 = the frame is glass; the compositor then blends the whole window except the opaque client
part. uxtheme paints such a frame twice, over black and over white, and writes the difference as per-pixel alpha (the
black pass is the premultiplied color), so the caption background is clear and text, glyphs and icons keep their
antialiased edges; the caption stays opaque when the app or the accent colors it; a pressed button repaints the whole
frame. Either gate off: unchanged. ncframe 31 passes on x86_64 and i386. Visual check:
`scripts/dwm-glassframe-visual-probe.c`.
Windows 10/11 geometry for glass frames that are not maximized (also `dlls/win32u/defwnd.c`): the left, right and
bottom frame bands are an invisible resize area (they still hit-test as sizing borders), the 1 px border runs along the
visible frame and the caption buttons move inward by the band width, in painting and in
`handle_modern_nc_hit_test` alike; `DWMWA_EXTENDED_FRAME_BOUNDS` reports the visible frame. The compositor clips to it,
rounds it (8 px unless `DWMWCP_DONOTROUND`) and draws a soft shadow outside it.

## user32/dwmapi: blur behind and ACCENT_POLICY (P12b) (2026-11-02)

`dlls/user32/win.c`, `dlls/dwmapi/dwmapi_main.c`, `include/wine/dwm_protocol.h`. `SetWindowCompositionAttribute`
accepts `WCA_ACCENT_POLICY` (19): it validates the window and the size, maps `ACCENT_ENABLE_GRADIENT` (1),
`ACCENT_ENABLE_TRANSPARENTGRADIENT` (2), `ACCENT_ENABLE_BLURBEHIND` (3) and `ACCENT_ENABLE_ACRYLICBLURBEHIND` (4) to
the private attribute `DWM_ATTR_WINE_BLUR` (0x80000001; mode plus a tinted flag) and `GradientColor` to
`DWM_ATTR_WINE_TINT` (0x80000002; opaque for state 1, used by state 3 only with accent flag 2), and passes them to
`DwmSetWindowAttribute` in a dwmapi loaded on demand; it returns TRUE. Other attributes keep the stub's failure.
`DwmEnableBlurBehindWindow` with `DWM_BB_ENABLE` sets the same attribute; with `DWM_BB_BLURREGION` the bounding box
of `hRgnBlur` goes to `DWM_ATTR_WINE_RGN_LT`/`_RB` (0x80000003/4) and the blur is limited to it.
`DwmSetWindowAttribute` accepts the private attributes; with `DwmAlpha` a window that has no glass yet
becomes a glass sheet, and loses it again when the blur is turned off. The blur itself needs the shell's
`DwmMaterials` gate. Gates off: the calls succeed and nothing is drawn differently.

## dcomp/winex11/wined3d: transparent DComp targets (P7b) (2026-11-03)

`dlls/dcomp/device.c`, `dlls/winex11.drv/init.c`, `dlls/wined3d/swapchain.c`. `dcomp_target_create` calls
`DwmExtendFrameIntoClientArea` (dwmapi loaded on demand) with sheet-of-glass margins for a top-level target window
with `WS_EX_NOREDIRECTIONBITMAP`; dwmapi applies it only with the `DwmAlpha` gate. `needs_offscreen_rendering`
returns TRUE for a window with `__wine_dwm_alpha`, so an opaque GL client window never covers the ARGB window.
`swapchain_gl_present` sends a target scene of such a window (with no GDI underlay) through the CPU composition and
`SetDIBitsToDevice` to the window's ARGB surface, premultiplied, instead of the GL drawable. Gate off: unchanged.

Correction (2026-12-11): this was verified on the WineExplorer-FX VM only (Mesa svga, a real X server, the wexcomp
compositor, `scripts/dwm-dcomp-alpha-visual-probe.cpp`). It does not show on Xvfb with llvmpipe, nor with the composing
shell on the build machine: the top-level window was black (BNPAD-31, fixed in the entry "wined3d, win32u, dxgi:
a DwmAlpha top-level target on the screen"). Why it showed on the FX VM is a guess, not a finding: a GPU-backed
redirected client window that is not black at start, so the stale offscreen blit was invisible there.

## dwmapi: iconic thumbnails (P9) (2026-11-03)

`dlls/dwmapi/dwmapi_main.c`, `dlls/dwmapi/dwm_client.c`, `dlls/dwmapi/dwmapi.spec`, `include/wine/dwm_protocol.h`.
`DwmSetIconicThumbnail` and `DwmSetIconicLivePreviewBitmap`, after the existing checks, copy the bitmap (at most
4096x4096, else `E_INVALIDARG`) as top-down BGRA into a section named `Local\__wex_dwm_iconic_<hwnd>` or
`Local\__wex_dwm_iconic_live_<hwnd>`, sized to the picture, which the process keeps open while the window lives (32
windows per process); the live preview also records the client offset and the window's restored rectangle.
`DwmInvalidateIconicBitmaps` clears both. New private export `WexDwmpGetAttr` reads an attribute as the broker holds it, so the
shell sees `DWMWA_HAS_ICONIC_BITMAP` set by another process. The shell draws the picture in its taskbar and Alt+Tab
previews (off unless `TaskbarThumbnails` / `AltTabThumbnails`). The section is readable and writable by the session,
like the other `Local\` DWM objects; a reader only ever gets a wrong preview picture. dwmapi now has a `DllMain`
that closes the sections on `FreeLibrary`; a section that already existed is never trusted to be large enough.

Review fixes (2026-11-03): `uxtheme/window.c` holds its own reference to dwmapi (`LoadLibraryW`) for its cached
`DwmGetWindowAttribute`. dwmapi makes a window glass for blur only when `DwmMaterials` is on too, and an explicit
`DwmExtendFrameIntoClientArea` takes over glass the blur made, so turning the blur off keeps the app's margins.

## uxtheme/win32u/dwmapi/winex11: Aero glass frames (P13) (2026-11-03)

`dlls/uxtheme/window.c`, `dlls/win32u/defwnd.c`, `dlls/dwmapi/dwmapi_main.c`, `dlls/winex11.drv/window.c`,
`include/winuser.h`. With `DwmFrameStyle` = 1 (set by a theme's `[WineExplorer] FrameStyle=aero`) next to
`DwmAlpha` and `DwmFrameEffects`, every captioned top-level window gets a Vista/7 glass frame: uxtheme asks dwmapi
for zero margins once per window, dwmapi marks the frame `__wine_dwm_frame` = 2 and, with `DwmMaterials`, blurs it
with the colorization color. uxtheme draws the active style's `DWMWindow` parts (Windows 7 part numbers) over the
glass and stores the caption buttons' geometry in `__wine_nc_buttons` (`NCFRAME_BUTTONS` in winuser.h), which
win32u's hit test reads. winex11 publishes frame flag 2, so the compositor shows the frame to the window's edges with
6 px corners. Without glass the themed frame is drawn (Vista Basic) and hit-tested the classic way; a style without
`DWMWindow` parts falls back to the Windows 10/11 glass frame. Style 0 (default): unchanged.

`dlls/uxtheme/draw.c`, `msstyles.c`, `msstyles.h` (P13, 2026-11-03): an atlas image named by a disk stream property is
loaded from the STREAM resource only (`MSSTYLES_LoadBitmap` takes `is_stream`; the image cache keys on it), because
resource ids are per type and Windows 7 styles also carry an IMAGE with the same id. A part-level atlas rectangle is a
vertical strip of states; a state-level one is used as is. Atlas parts count as image backgrounds in the size,
content-rect and transparency queries too.

`dlls/uxtheme/stylemap.c` (P13, 2026-11-03): INI (XP format) styles may define the `DWMWindow` class with the Windows 7
part names (frames, caption buttons, glyphs, `TEXTGLOW`); its states (ACTIVE/INACTIVE, NORMAL/HOT/PRESSED/DISABLED)
are listed once for all parts, which `MSSTYLES_LookupPartState` now accepts as a fallback (no other class lists any).

`dlls/win32u/defwnd.c`, `dlls/uxtheme/window.c` (polish, 2026-11-03): with `DwmFrameEffects`, the caption button under
the pointer is kept in the window property `__wine_nc_hot` (set on WM_NCMOUSEMOVE with a non-client leave tracking,
cleared on WM_NCMOUSELEAVE) and the frame repainted; uxtheme draws it hot (Aero: the style's HOT state; the Windows
10/11 frame: gray, red for close).

`dlls/dwmapi` (`dwmapi_main.c`, `dwmapi.spec`), `dlls/uxtheme/window.c`, `dlls/win32u/defwnd.c` (polish, 2026-11-03):
a theme that switches `DwmFrameStyle` while windows live switches their frames. WM_THEMECHANGED repaints the frame
(with `DwmFrameEffects`); uxtheme calls the new private export `WexDwmpRefreshFrame` for a glass frame that does not
match the style: Aero glass that uxtheme asked for goes away under the Windows 10/11 style, other glass is marked
again with its margins. The Aero blur dwmapi adds is remembered (`__wine_dwm_blur_auto`) and removed with it; an
application's own blur replaces it.

Review fixes (Codex, 2026-11-03): an application's blur request is never replaced by the automatic Aero blur; an
application's own `DwmExtendFrameIntoClientArea` makes the glass its own (a frame style switch keeps it); every theme
change refreshes glass frames once (a new colorization recolors the Aero blur); `__wine_nc_buttons` is removed whenever
the Aero painter does not draw; button geometry is clamped to what the property holds before painting (300 % dpi).

`dlls/uxtheme/window.c` (2026-11-03, docs/CAPTION_BUTTONS.md): the Windows 10/11 frame colours follow measurements on a
Windows 11 host: flat #F3F3F3 (light) and #202020 (dark), active and inactive, close hover #C42B1C, inactive light glyph
#929292. The Aero frame takes its caption button sizes from the style's `DWMWindow` parts.

## winewayland.drv/dwmapi: DWM glass on Wayland (P5) (2026-11-03)

`dlls/winewayland.drv/{window.c,window_surface.c,wayland_surface.c,waylanddrv.h}`, `dlls/dwmapi/dwmapi_main.c`,
`include/wine/dwm_protocol.h`. A window with the `__wine_dwm_alpha` property (DwmAlpha) gets an ARGB8888 buffer; on flush
the alpha byte is forced to 0xff outside the glass area (the frame when it is not glass, the client interior inside the
margins) and kept inside it, and the surface's opaque region is set to the opaque area. Without the property nothing
changes. dwmapi publishes the glass frame kind as the private broker attribute `DWM_ATTR_WINE_FRAME` (0 none, 1
Windows 10/11, 2 Aero) so the shell can tell the compositor to round and shadow the frame.

## dcomp: align with Wine-Staging conformance tests (2026-11-03)

Wine `dlls/dcomp/{device.c,dcomp.spec,Makefile.in,tests/Makefile.in,tests/dcomp.c}`, `configure.ac`.
Brings Wine's DirectComposition device implementation in line with the behavior validated by
CodeWeavers' Wine-Staging DirectComposition test suite (Zhiyi Zhang):
- Export validation: DCompositionCreateDevice accepts only IID_IDCompositionDevice (returning
  E_NOINTERFACE otherwise); DCompositionCreateDevice2 and DCompositionCreateDevice3 accept
  IID_IDCompositionDevice and IID_IDCompositionDesktopDevice; NULL out pointer returns E_INVALIDARG
  for all three creation exports, CreateTargetForHwnd, and CreateVisual (patches 0003, 0005, 0006, 0022).
- Version-gated QueryInterface: device QI exposes IDCompositionDevice2 and IDCompositionDesktopDevice
  only on version >= 2 devices, and IDCompositionDevice3 on version >= 3 devices. Visuals created
  from a v1 device reject IDCompositionVisual2 with E_NOINTERFACE (patches 0009, 0011, 0067).
- Argument validation: CreateTargetForHwnd rejects GetDesktopWindow() with E_INVALIDARG (0008);
  SetRoot returns E_INVALIDARG if the visual is already the root of another target (0015);
  SetBackFaceVisibility validates the enum values (0039); AddVisual returns E_INVALIDARG without
  silent reparenting if the visual is already a child or a root (0039) and does not take an extra
  COM reference on pending child visuals; SetContent validates that content supports swapchain or
  surface interfaces or returns E_INVALIDARG (0013, 0051).
- SetOffsetX/SetOffsetY over-validation removed: any float is accepted and stored (0043).
- Target window property safety: replaces target object pointer in the window property table with
  a sentinel value (HANDLE)1, avoiding cross-process pointer leaks.
- Conformance test suite: ported 12 unit tests from staging covering device creation, targets,
  visuals, SetRoot, SetContent, SetOffsetX, AddVisual, and enum validation.

## uxtheme, dwmapi: composited text, buffered paint alpha, DWM attribute accuracy (2026-11-03)

Wine `dlls/uxtheme/{draw.c,buffer.c,uxthemedll.h,tests/glass.c,tests/Makefile.in}`, `dlls/dwmapi/dwmapi_main.c`.
- DrawThemeTextEx honours DTT_COMPOSITED, DTT_GLOWSIZE, DTT_CALCRECT and the colour properties (glow
  and shadow on glass title text).
- Buffered paint keeps per-pixel alpha: BPPF_ERASE clears the buffer, BufferedPaintSetAlpha works on
  the glass bitmap.
- DwmIsCompositionEnabled reports the real gate state; DwmGetWindowAttribute round-trips FLIP3D_POLICY
  and EXCLUDED_FROM_PEEK; DwmGetColorizationParameters returns the theme colours.
- New test `uxtheme/tests/glass.c`.
- **Fixed 2026-11-11** (Wine branch `claude/vintner-boot-integration`, `4a1d6d5a25e`, with the Safe Mode commits). The clipping this change added to `BeginBufferedPaint` left every buffered paint into a window DC empty
  (black), so the taskbar, its task band and the Quick Launch toolbar were black and showed no task buttons:
  - `ExtSelectClipRgn(RGN_AND)` ran before the buffer bitmap was selected. A new memory DC is 1x1, and the clip
    region that `RGN_AND` starts from is the DC's device rectangle, so the buffer was clipped to one pixel. The
    bitmap is now selected first.
  - The system region (`GetRandomRgn(SYSRGN)`, used when the target has no clip region) is in screen coordinates,
    and the offset into the buffer had the wrong sign. The region is now moved by `GetDCOrgEx`, then from the
    target's device coordinates to the buffer's.
  - New test `test_buffered_paint_window` in `uxtheme/tests/system.c`: a window away from the screen's origin, part
    of it filled through a buffer, the pixels read back. It failed before the fix and passes in the VM (64-bit and
    32-bit). The suite's one failure is older: `system.c:1053`, a `todo_wine` that this change's `BufferedPaintClear`
    now passes. In the VM the taskbar is painted again in both sessions, with buttons for Notepad and for an xterm
    through XWayland.

## dcomp: IDCompositionSurfaceFactory and IDCompositionSurface BeginDraw/EndDraw (2026-11-04)

Wine `dlls/dcomp/{device.c,Makefile.in,tests/Makefile.in,tests/dcomp.c}`. Ports the behaviour of Wine-Staging's
DirectComposition series (patches 0047-0054, LGPL-2.1+): CreateSurfaceFactory and CreateSurface on the
Device2/Device3/desktop devices (formats B8G8R8A8, R8G8B8A8, R16G16B16A16F; alpha PREMULTIPLIED/IGNORE), a physical
`ID3D11Texture2D` on the application's device, and the BeginDraw/EndDraw state machine (one active draw per
device, whole-surface first draw, busy error reported before rectangle validation). Surface content is not yet
composed onto targets; virtual surfaces, SuspendDraw, ResumeDraw and Scroll stay stubs. Tests ported from
staging; dcomp test 917/917 on x86_64 and i386.

## dcomp, dxgi, d3d11, wined3d: surface content in the retained composition (P7b slice 1, 2026-11-04)

Wine `dlls/dcomp/device.c`, `dlls/dxgi/swapchain.c`, `dlls/d3d11/{texture.c,d3d11_private.h}`,
`dlls/wined3d/{swapchain.c,wined3d.spec}`, `include/wine/{wined3d.h,winedxgi.idl}`. A DirectComposition surface is
accepted as visual content; builtin interfaces `IWineDCompSurface` (physical texture, content valid after EndDraw)
and `IWineD3D11Texture` (wined3d texture) let dxgi turn the last ended draw into a retained frame through the new
`wined3d_dcomp_frame_create_from_texture` / `wined3d_dcomp_frame_release` exports. Not presented yet without a
swapchain producer (slice 2, in progress); dcomp tests 917/917 on x86_64 and i386.

## dcomp, dxgi, wined3d: surface-only composition producer (P7b slice 2, groundwork, 2026-11-04)

Wine `dlls/dcomp/{device.c,tests/dcomp.c,tests/Makefile.in}`, `dlls/dxgi/swapchain.c`, `dlls/wined3d/{swapchain.c,wined3d.spec}`,
`include/wine/{wined3d.h,winedxgi.idl}`; reverts the slice 1 `dlls/d3d11` private interface. A target whose scene has
surface content but no swapchain gets a lazily created 1x1 composition swapchain as producer (revoked when a real
swapchain layer appears or the scene goes away). dxgi snapshots a surface through a D3D11 staging copy into
`wined3d_dcomp_frame_create_from_pixels` (replaces `_create_from_texture`, which acquired a GL context off the CS thread
and asserted); wined3d takes its own frame references. A never-drawn surface composes as nothing. Verified on screen with X grabs (`scripts/check-dcomp-surface-screen.sh`): green, then yellow after Commit; the
test's three GetPixel checks stay todo_wine because winex11 presents GL to a child drawable GDI does not read; dcomp 941 tests, 0 failures.

## dcomp, dxgi, wined3d: harden the P7b surface composition (2026-11-04)

Wine `dlls/dcomp/device.c`, `dlls/dxgi/swapchain.c`, `dlls/wined3d/swapchain.c`. Code-review fixes for the P7b
DirectComposition work: (1) dxgi's surface frame staging copy now serializes with the app thread through
`ID3D11Multithread` Enter/Leave on the surface device's immediate context (the same lock the app's D3D11 calls take),
so a concurrent draw/EndDraw cannot race the CopyResource/Map/Unmap; (2) the device commit is all-or-nothing across
bindings: every producer is activated before the visual tree is switched, and a failed activation revokes the
already-activated bindings and leaves the previous scene and tree intact; (3) auxiliary-producer revocation is
deferred until the commit is known to succeed, so a failed transaction keeps it; (4) a surface frame capture failure
(OOM, staging create, Map) now returns the D3D11 HRESULT (typically `E_OUTOFMEMORY`) instead of collapsing to
`E_NOTIMPL`, with the previous scene left intact; (5) wined3d's `set_target_scene` tracks the number of layers whose
references were acquired and releases exactly those on failure, instead of truncating `layer_count`; (6) duplicate
producer preparation is deduplicated by the content `IUnknown` (the underlying object) rather than the
`IWineDCompSwapChain` interface pointer. dcomp 941 tests, 3 todo, 0 failures on x86_64 and i386; on-screen check
(`scripts/check-dcomp-surface-screen.sh`) shows green then yellow. The dxgi conformance failures (display/adapter
rects, refresh rate, factory refcount) are unchanged by this work: a dxgi dll built from commit `29696397` (which did
not touch the dxgi module) reports the identical set, so they predate the dcomp work.

Note on the commit transaction above: a failed activation revokes the producers already activated in that commit (their
previous scene is not re-published, so a failure blanks them rather than mixing old and new); the visual tree and
the auxiliary producers are only changed after every activation succeeded. The dxgi conformance failures seen in
the harness (67 in a plain 1024x768 Xvfb prefix: display-mode, monitor-rect and factory-refcount checks) are identical
with the dxgi dll from before the dcomp work, so they predate it.

## dcomp: complete surface draw controls, scrolling and virtual surfaces (2026-11-04)

`wine/dlls/dcomp/device.c`, `wine/dlls/dcomp/tests/dcomp.c`: implement
`IDCompositionSurface::SuspendDraw` / `ResumeDraw` with the device-wide active-draw
state, physical `ID3D11Texture2D` backing and `content_valid` preservation;
implement validated immediate `Scroll` through a temporary D3D11 texture; and
expose virtual surfaces from the factory, Device2, Device3 and desktop-device
entry points. Virtual surfaces allow a partial first BeginDraw and implement
overlap-preserving Resize plus validated no-op Trim, bounded to the 11_0
16384-by-16384 texture limit. The conformance additions cover suspend/resume
contention, Scroll, partial virtual drawing, Resize and Trim. Static inspection
only; the user will build and run the 941+ test suite on i386 and x86_64.

## dcomp: IDCompositionSurfaceUnknown resize compatibility (2026-11-04)

`wine/dlls/dcomp/device.c`, `wine/dlls/dcomp/tests/dcomp.c`: ported the Wine-Staging 0063/0064
`IDCompositionSurfaceUnknown` ABI (IID `5680c979-14c8-48b5-8b92-3247379fd907`) onto the existing
surface object. The inherited public surface methods remain backed by our retained physical texture,
`IWineDCompSurface`, SuspendDraw/ResumeDraw/Scroll state, and virtual-surface interface. Unknown1–2
and Unknown4–99 return `E_NOTIMPL`; Unknown3 validates nonzero, bounded dimensions, rejects any
device-wide active draw with `DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED`, preserves the overlapping
texture contents, replaces the physical texture, and invalidates the old draw/content state. The
ported `test_surface_interface` assertions cover `E_INVALIDARG` for zero dimensions, `S_OK` for valid
resize, busy-draw rejection, and post-resize bounds validation, based on staging patch 0064 by Zhiyi Zhang.
Static inspection only; the user will build and run dcomp tests under Wine on x86_64/i386 and natively
on Windows 11.
Native check of the surface-interface test on the Windows 11 host (build 26300) crashes at the first successful
`Unknown3` resize, so that interface is undocumented and unstable across Windows versions: the test follows staging's
layout and was only verified under Wine (1002 tests, 0 failures, x86_64 and i386); the staging stack-pointer check
(removed upstream by patch 0065) is not ported.

## services.exe: single instance in WoW64 prefixes (2026-11-05)

`wine/programs/services/services.c` takes the named mutex `__wine_SvcctlInstance` after creating the started event. A
second `services.exe` (the 32-bit and 64-bit `wineboot --init` can start two within ~200 ms in a WoW64 prefix, before
either sets the started event) waits for the started event and exits 0 instead of building a second service database.
Verified in the QEMU guest with the Chrome updater service (it now reaches the dispatcher and reports running) and with
the advapi32 `service` test (759/777 tests, 0 failures). See `CHROME_INSTALLER_ANALYSIS.md` section 9.

## user32: GetPointerDevice (2026-11-05)

`wine/dlls/user32/misc.c` and `user32.spec` export `GetPointerDevice` (previously a commented-out stub). It fails like the native export does for an invalid
handle (`ERROR_INVALID_HANDLE`, or `ERROR_INVALID_PARAMETER` for NULL, checked on Windows 11), because
`GetPointerDevices` reports no devices and so no handle is valid. Chromium delay-loads
the export during start-up and aborts with a delay-load failure (`DelayLoad-ModuleName` USER32.dll, last error 127)
when it is missing; the official Chromium installer itself passes. Test: `dlls/user32/tests/input.c`
`test_GetPointerDevice`.

## dcomp: no magnitude limit on visual transforms (2026-11-05)

`wine/dlls/dcomp/device.c` (`dcomp_visual_SetTransform_locked` and the commit-time accumulated transform) only rejects
non-finite matrix values. The earlier 64x scale and 1048576 translation limits were arbitrary and made Chromium's
GPU process abort (`dc_layer_tree.cc` check, `E_INVALIDARG`) when it scaled a 1x1 solid-colour surface to the layer
size. Test: `test_visual_SetTransform_scale` in `dlls/dcomp/tests/dcomp.c` (passes on Windows 11 and Wine). See
`CHROMIUM_DCOMP_ANALYSIS.md`.

## server: registry key security descriptor calls ignore the handle access (2026-11-05)

`wine/server/handle.c` (`get_security_handle_obj`, used by `set_security_object` and `get_security_object`): for a registry
key the descriptor right (`WRITE_DAC`, `WRITE_OWNER`, `READ_CONTROL`, `ACCESS_SYSTEM_SECURITY`) is checked against the
caller's token and the key's descriptor, not against the access bits of the handle. Windows does the same: on Windows 11 a
key created with `KEY_WRITE` or reopened with `KEY_SET_VALUE` can have its DACL read and changed through `GetSecurityInfo` and
`SetSecurityInfo` (probe `ChromiumLab/guest-sysrole/probes/keywrite_dacl.c`, native results all 0). Other object types keep
the handle check. Reason: Chromium's updater service creates `ClientStateMedium` with `KEY_WRITE` and then calls
`AddAllowedAce`, which returned 0x80070005 and made the Chrome installers fail. Test: `test_regkey_descriptor_handle_access`
in `dlls/advapi32/tests/security.c` (the same calls pass on Windows 11 and under Wine). See `CHROME_INSTALLER_ANALYSIS.md`
section 15.

## rpcrt4: LPWSTR and LPSTR parameters in the typelib marshaller (2026-11-05)

`wine/dlls/rpcrt4/ndr_types.idl` (the reference method that generates the shared format strings gets `[in, string] wchar_t *`
and `[in, string] char *` parameters) and `ndr_typelib.c` (`write_oleaut_tfs`, `type_memsize`, `get_stack_size`,
`get_param_info`) support `VT_LPWSTR` and `VT_LPSTR` parameters, which the Chrome updater's type library uses
(`get_param_info unhandled type 31` made `CreateStubFromTypeInfo` fail with `E_NOTIMPL`, the updater's COM calls returned
`E_NOINTERFACE` and the Chrome MSI failed with 1627). Verified in the QEMU guest: with the change the Chrome enterprise MSI
installs (exit 0, `Program Files\Google\Chrome\Application\chrome.exe`). Only the `[in]` pointer form is covered; `[out]
LPWSTR *` is not. A unit test in `dlls/oleaut32/tests/tmarshal.c` is still to be written (see `TYPELIB_PROXYSTUB_ANALYSIS.md`).

## combase: IClientSecurity::SetBlanket on proxies (2026-11-05)

`wine/dlls/combase/marshal.c`: `ProxyCliSec_SetBlanket` accepts the blanket and records it in the proxy manager (`blanket_*`
fields); `ProxyCliSec_QueryBlanket` returns the recorded values once set and, before that, the defaults measured on Windows 11 (WINNT, authz none, PKT_PRIVACY, IDENTIFY). Security is
not enforced for the local transport; the change only stops `CoSetProxyBlanket` from failing with `E_NOTIMPL`. The Edge updater
calls it (PKT_PRIVACY, IMPERSONATE) on its update-service proxy and treats a failure as fatal ("Failed to install apps
0x80004001", MSI 1627). Verified in the QEMU guest: with the change the Edge enterprise MSI installs (exit 0,
`Edge\Application\156.0.4314.58`) and the installed Edge passes the browser fixture (WebGL and WebGL2). `dlls/ole32/tests/marshal.c` has `test_proxy_blanket` and the stale `todo_wine` markers of `test_client_security` are gone; the whole
`marshal` suite passes on Windows 11 natively (1174 tests, 0 failures) and under Wine (1249/1252 tests, 0 failures).

## d3d12: include the D3D11 headers before initguid.h (2026-11-06)

`wine/dlls/d3d12/d3d12_main.c` includes `d3d11_4.h` before `initguid.h`. Our `winedxgi.idl` now imports `d3d11.idl` (for the
DirectComposition surface interfaces), so `winedxgi.h` pulled the D3D10/D3D11 headers in after `initguid.h`, `d3d12_main.o`
defined their IIDs itself and `d3d12.dll` failed to link against `libdxguid` (multiple definition of `IID_ID3D10*`). A fresh
full build (the ISO build) hit it; incremental dev builds had not rebuilt d3d12.

## U1-R0A: unpackaged identity ABI and token exports (isolated UWP branch)

Wine commit `800dc315` on `codex/uwp-runtime` adds the token identity exports,
validates explicit process and token handles using existing server query paths,
and retains no-package/no-application behavior for unpackaged callers. Changes
are in `dlls/kernelbase/version.c`, `dlls/kernelbase/kernelbase.spec`,
`include/appmodel.h`, and `dlls/kernel32/tests/version.c`; there are no server
or protocol changes. The isolated candidate built for x64 and x86; version tests
reported 541 checks per architecture, zero failures and two skips. The unchanged
MSVC identity probes matched recorded native unpackaged results on both ABIs;
owned wineserver cleanup returned kill=0, wait=0. This incremental candidate
and the unpackaged probes do not prove packaged context, `RtlQueryPackageIdentity`,
or a clean combined production build. It is not integrated into the parent gitlink.

## U1-R2/R3: package context, activation by AUMID, package resolver (isolated UWP branch, 2026-11-12)

Wine commit `060a1b29` on `codex/uwp-runtime` (then merged with development `4e3eada5` as `17e95a4f`); not in the
shared checkout or the parent gitlink. Design: `docs/uwp/DESIGN_PACKAGE_CONTEXT.md`. Stock-Wine files changed:

- `server/uwp_context.c`, `server/uwp_context.h` (ours, replacing the inert storage block; `uwp_context_test.c`
  removed), `server/Makefile.in`: the package catalog of the prefix (`appx-catalog/PackageFullName.wexappx`) and the
  immutable context built from a record.
- `server/protocol.def` (and the generated `request_handlers.h`, `request_trace.h`, `include/wine/server_protocol.h`):
  `set_token_package`, `get_token_package`.
- `server/token.c`, `server/security.h`: `package` and `package_pending` in `struct token`, copied by
  `token_duplicate`, released in `token_destroy`; the two handlers; `token_package_pending`,
  `token_package_check_image`.
- `server/process.c`, `server/process.h`: `is_process_token`; `set_process_info` refuses a token whose context is
  pending; `init_process_done` refuses a process whose context is pending.
- `server/mapping.c` (`map_image_view`): the first executable image of a process with a pending context must be the
  executable of the catalog record (device and inode), else `STATUS_ACCESS_DENIED`.
- `include/winternl.h`: Wine-private `TokenWinePackage` (1000) and `WINE_TOKEN_PACKAGE_INFORMATION`.
  `dlls/ntdll/unix/security.c`: the class in `NtQueryInformationToken` and `NtSetInformationToken`.
  `dlls/wow64/security.c`: passed through.
- `dlls/kernelbase/version.c`: `GetCurrentPackageFullName`, `GetCurrentPackageFamilyName`, `GetCurrentPackagePath`,
  `GetCurrentPackageId`, `GetCurrentPackageInfo` (not implemented for a packaged process, no longer "no package"),
  `GetCurrentApplicationUserModelId`, `GetPackageFullName`, `GetPackageFamilyName`, `GetPackageFullNameFromToken`,
  `GetPackageFamilyNameFromToken` read the context of the token. Unpackaged results are unchanged.
- `dlls/combase/roapi.c` (`RoGetActivationFactory`): a class declared by the package of the process is loaded from
  that package's module only (`LOAD_WITH_ALTERED_SEARCH_PATH`); every other class and every process without a
  context takes the unchanged lookup.
- `dlls/twinapi.appcore`: new `activation_manager.c`, `activation_manager.rgs`, `twinapi.appcore.rc`; `Makefile.in`,
  `main.c` (`DllGetClassObject`), `private.h`. `CLSID_ApplicationActivationManager` with a `DllSurrogate` AppID, so a
  local-server request reaches `dllhost.exe`; the object marshals itself to an in-process manager.

No change to `new_process`, `create_process`, elevation, groups, privileges, integrity or ACL checks. Verified in the
owned U1 guest (candidate `u1r2-1`, fresh prefix per architecture, `tests/uwp/u1_0/run-wine-packaged.sh`): the
unchanged MSVC-built fixture, activated by AUMID through `launcher.exe`, passes all ten checks of `expected.txt` on
x64 and x86 with the three HRESULTs of the Windows 11 run; the gate (absent, wrong value, wrong type) refuses and
starts nothing; 14 server-refusal cases pass per architecture (`context-negatives.c`). windows.storage (599) and
kernel32 version (541, two skips) pass on both architectures; `rpcrt4_test server` has only the two known
`server.c:1269` failures of `d668329f`. Not done: an installer, `RtlQueryPackageIdentity`, package dependencies, a
server-side gate, x86 packaged activation on Windows.

Later on 2026-11-12: the branch was merged with development `1b30806c` (`531b8427`, pushed to origin). A clean
both-architecture build of that tree, verified file by file against the commit, passed the packaged fixture run
(all checks, both architectures), windows.storage and kernel32 version, with the same two known `rpcrt4` failures.
`src/programs/wexappx` (project code, no stock change) installs, lists and removes packages; its 59-check
end-to-end test (`tests/uwp/u1_0/test-wexappx.sh`) passed on that build.

## U1.1: view lifecycle of CoreApplication.Run (isolated UWP branch, 2026-11-12)

Wine branch `codex/uwp-runtime`. Design and assumptions: `docs/uwp/DESIGN_LIFECYCLE.md`. Stock-Wine files changed:

- `dlls/windows.ui`: new `dispatcher.c` (CoreDispatcher, IAsyncAction of RunAsync, event handler lists), new
  `window.c` (the CoreWindow of a view, its event arguments, private exports `WineUICreateCoreWindow` and
  `WineUIDetachCoreWindow` in `windows.ui.spec`); `corewindow.c` (`GetForCurrentThread` finds the window of a view
  thread instead of returning NULL); `private.h`, `Makefile.in`.
- `dlls/twinapi.appcore`: `core_application.c` (ICoreApplication, ICoreApplicationExit, ICoreImmersiveApplication
  with a working `Run`; the factory methods are unchanged), new `core_view.c` (CoreApplicationView,
  LaunchActivatedEventArgs, handler lists); `private.h`; `Makefile.in` (`kernelbase` import).
- `include/windows.applicationmodel.activation.idl`: `ILaunchActivatedEventArgs` (IID as in the Windows SDK).

Verified in the owned U1 guest on candidate `u11-1`, fresh prefix per architecture: the MSVC-built view probe passes
35 checks on x64 and x86 and the unpackaged control fails as designed; windows.ui (12, 82) and twinapi (73),
windows.storage (599), kernel32 version (541), the U1.0 packaged fixture and the 59-check install test pass on both
architectures; `rpcrt4_test server` has only its two known failures. Not measured on Windows.

Later on 2026-11-12 (U1.1, measured on Windows 11): the lifecycle was aligned with a native UWP probe run on Windows
(`tests/uwp/u1_1`, `docs/uwp/DESIGN_LIFECYCLE.md`). Additional stock-Wine changes: `server/uwp_context.c`,
`uwp_context.h`, `token.c`, `protocol.def` (the `get_token_package` reply carries the entry point),
`include/winternl.h` and `dlls/ntdll/unix/security.c` (`WINE_TOKEN_PACKAGE_INFORMATION.entry_point_len`),
`dlls/combase/roapi.c` (class table offset); `dlls/windows.ui` (`dispatcher.c`, `window.c`, new private export
`WineUIExitCoreWindow`); `dlls/twinapi.appcore` (`core_application.c`: the view on its own thread, `Exit`;
`core_view.c`: inline launch activation, `SplashScreen`). Behaviour: see the design note. The same unchanged MSVC-built
UWP probe passes on Windows 11 (x64, x86) and on Wine (x64, x86).

Later on 2026-11-13 (U1.1b, presentation and input, measured on Windows 11): `dlls/windows.ui/window.c` creates the
native window behind a CoreWindow (class `Windows.UI.Core.CoreWindow`, created on the view thread by `Activate` or by
`ICoreWindowInterop::WindowHandle`) and raises Visible/Activated/InputEnabled, activation changes, `SizeChanged`, key,
character and pointer events from its messages; new `dlls/windows.ui/pointer.c` (PointerEventArgs, PointerPoint,
PointerPointProperties, PointerDevice for a mouse); new `include/windows.ui.core.corewindow.interop.idl`
(`ICoreWindowInterop`) with its entry in `include/Makefile.in`; `dlls/dxgi/factory.c`
(`CreateSwapChainForCoreWindow` gets the window handle through `ICoreWindowInterop` and creates the swap chain for it,
it was `E_NOTIMPL`). Tests: `tests/uwp/u1_1` (`ViewPresent`, `inject.c`, `expected-present.txt`), run under Xvfb;
the swap chain needs a Wine with OpenGL or Vulkan; it passes on the guest build made with those headers.

Later on 2026-11-13 (U1.2, package information, measured on Windows 11 with `tests/uwp/u1_1` application `ViewPkgapi`):
`dlls/kernelbase/version.c` (new: `GetCurrentPackageInfo`, `OpenPackageInfoByFullName` and `...ForUser`, `GetPackageInfo`,
`ClosePackageInfo`, `GetPackageApplicationIds`, `GetPackagePathByFullName`, `GetStagedPackagePathByFullName`,
`GetPackagesByPackageFamily`, `FindPackagesByPackageFamily`, `PackageFamilyNameFromId`,
`PackageNameAndPublisherIdFromFamilyName`, `ParseApplicationUserModelId`, `GetApplicationUserModelId`; they read the
catalog records of the prefix as information, the identity of a process still comes from its token), `kernelbase.spec`,
`dlls/kernel32/kernel32.spec` (forwarders), `include/appmodel.h` (`PACKAGE_INFO`, `PACKAGE_INFO_REFERENCE`, the
`PACKAGE_FILTER_*` flags, the MSVC x86 alignment of `PACKAGE_VERSION`, prototypes), `server/uwp_context.c` (the catalog
record accepts `publisher` and `dependency` lines), `dlls/windows.ui/window.c` (`Activate` without a display leaves the
window invisible and the application running). WineExplorer: `src/programs/wexappx` and `tests/uwp/u1_0/register-wine.py`
write the publisher into the catalog record. The same unchanged probe passes 39 package API checks on Windows (x64) and
on Wine (x64, x86).

Later on 2026-11-13 (U1.3, package dependencies, measured on Windows 11, `tests/uwp/u1_3`): `dlls/twinapi.appcore/
activation_manager.c` (the started process gets the folders of its direct dependencies in front of `PATH`),
`server/uwp_context.c` (the record accepts a `framework` line). WineExplorer: `src/programs/wexappx` resolves
`PackageDependency` against the installed packages and records `framework` and `dependency` lines.

Later on 2026-11-13 (U1.4, application data, measured on Windows 11, `tests/uwp/u1_1` application `ViewAppdata`):
`dlls/windows.storage.applicationdata` (`applicationdata.c` rewritten, new `propertyset.c`, `classes.idl`, `main.c`,
`private.h`, `Makefile.in`, test `tests/data.c`): `ApplicationData.Current` for the package of the process
(`%LOCALAPPDATA%\Packages\<family>\LocalState`, `TempState`, `RoamingState`, `LocalCache`, created on first use;
`ERROR 0x80073D54` for an unpackaged process), `LocalSettings` and `RoamingSettings` (typed values, containers, composite
values, kept in `HKCU\Software\WineExplorer\Packages\<family>`), `ClearAsync`, `ClearAllAsync`, `Version`, `DataChanged`.
Not done: `StorageFile`/`FileIO` of the folders (other APIs), `MapChanged` events, `GetPublisherCacheFolder`.

Later on 2026-11-13 (U1.5, storage files, measured on Windows 11, `tests/uwp/u1_1` application `ViewStorage`):
`dlls/windows.storage`: `folder.c` rewritten (one object for a file or a folder: `StorageFolder` create, get, list,
rename, delete; `StorageFile` copy, move, replace, rename, delete, type, content type; `BasicProperties`;
`GetFileFromPathAsync`, `GetFileFromApplicationUriAsync` for `ms-appdata:` and `ms-appx:`), new `fileio.c` (`FileIO`,
`PathIO`), new `vector.c` (a copy of `dlls/windows.media.speech/vector.c`), new `storage_private.idl`
(`IStorageFileStatics`, `IStorageFolder2`, `IStorageItemProperties`, `IStorageFilePropertiesWithAvailability`), `async.c`
(typed operations, a string result, `IAsyncAction`), `classes.idl`, `main.c`, `private.h`, `Makefile.in` (imports
`advapi32`). `dlls/wintypes`: new `datareader.c` (`DataReader.FromBuffer`), `classes.idl`, `main.c`, `private.h`,
`Makefile.in`. `include/windows.storage.idl` (`IFileIOStatics`, `IPathIOStatics`, `FileIO`, `PathIO`, iterables of
`StorageFile` and `StorageFolder`, vectors of strings), `include/windows.storage.streams.idl` (`IDataReader`,
`IDataReaderFactory`, `IDataReaderStatics`, `DataReader`, `DataReaderLoadOperation`). A folder object no longer keeps
a handle of its directory open (a kept handle delays the removal of the directory in Wine). Then file streams: new
`dlls/windows.storage/filestream.c` (`StorageFile.OpenAsync`, `OpenReadAsync`, `OpenSequentialReadAsync`,
`OpenTransactedWriteAsync`), `dlls/wintypes/storage.c` (the write methods, encoding, byte order and `FlushAsync` of
`DataWriter`), `dlls/wintypes/datareader.c` (`LoadAsync`). Not done: thumbnails, queries, `KnownFolders`.

2026-11-14 (U1.6, package resources, measured on Windows 11, `tests/uwp/u1_1` application `ViewResources`):
`dlls/windows.applicationmodel`: new `pri.c` (a reader of `resources.pri`: hierarchical schema, decision info, resource
map and data item sections; candidates chosen by qualifier priority, match and fallback score), new `resources.c`
(`ResourceLoader`, `ResourceManager`, `ResourceMap`, `NamedResource`, `ResourceCandidate`, `ResourceQualifier`,
`ResourceContext` with its qualifier map), new `map.c` and `vector.c` (copies of `dlls/wintypes/map.c` and
`dlls/windows.media.speech/vector.c`), `package.c` (`Package.Id`: a `PackageId` from `GetCurrentPackageId`),
`classes.idl`, `main.c`, `private.h`, `Makefile.in` (imports `advapi32`). New `include/windows.applicationmodel.resources.idl`
and `include/windows.applicationmodel.resources.core.idl`, `include/Makefile.in`. `include/appmodel.h` declares
`GetCurrentPackageId`. `include/windows.storage.idl` now defines `IStorageFileStatics` and gives `StorageFile` its
statics (before, the class was not registered, and only C++/WinRT's fallback of loading `Windows.Storage.dll` by name
found it); `dlls/windows.storage/storage_private.idl` loses that interface. Not done: `LoadPriFiles`, resources in
other PRI files (resource packs, framework packages), `CreateMatchingContext`, `MapChanged` events of the qualifiers,
`GetValueAsStreamAsync`, embedded data.

2026-11-14 (U1.1c, suspend and resume, measured on Windows 11, `tests/uwp/u1_1` application `ViewSuspend`):
`dlls/twinapi.appcore`: new `lifecycle.c` (Suspending with a deadline and a deferral, Resuming, EnteredBackground,
LeavingBackground, driven by the visibility of the main window; nothing after Exiting), `core_application.c`
(`ICoreApplication2`, the events go through `lifecycle.c`, the main window is watched before the application gets it),
`private.h`, `Makefile.in`. Not done: freezing a suspended process, `BackgroundActivated`, prelaunch.

2026-11-14 (XAML experiment step 1, an Uno application, `tests/uwp/xaml/uno-spike`): `dlls/win32u/class.c` and
`server/class.c` (`find_class`: a small instance value that is not a module handle finds the one local class of that
name, as Windows does; .NET passes a process handle), test in `dlls/user32/tests/class.c`; `dlls/bcp47langs/main.c`
(`GetUserLanguages` returns the user's preferred UI languages; `Makefile.in` imports `combase`; the test loses two
`todo_wine`); new `dlls/winlangdb` (`EnsureLanguageProfileExists`), `configure.ac`, `configure` (two lines by hand:
upstream's script comes from autoconf 2.73).

2026-11-14 (UWP XAML, Wine 51c29e50): `dlls/windows.ui.xaml/component.c` (new), `main.c`, `private.h`, `Makefile.in`
(imports `advapi32`): `DllGetActivationFactory` serves the classes it does not implement from an installed XAML
component. `HKLM\Software\Wine\Xaml` value `ComponentPath` names the directory of a self-contained .NET component
(XamlShim, built from the owner's Uno fork `zcomputerwiz/uno-uwp`, branch `wex/xamlshim`); the first such class
starts the runtime in the process through `hostfxr`, and every class goes to the component's activation entry. Without
a component the library behaves as before (its tests and combase's pass on x64 and x86).

2026-11-14 (UWP, Wine d64c1e10): `dlls/windows.globalization/calendar.c` (new), `main.c` (Calendar in
`DllGetActivationFactory`; `hstring_vector_create` no longer static), `private.h`, `classes.idl`, `Makefile.in` (imports
`advapi32`): `Windows.Globalization.Calendar` with both factories and `ITimeZoneOnCalendar`; Gregorian years 1 to 9999
in UTC, the local zone or a zone named by its IANA id; other calendar systems accepted by name, computed as Gregorian
(FIXME). `tests/globalization.c` `test_Calendar`, values measured on Windows 11 (x64 and x86 pass); Wine x64 and x86
pass with 10 `todo_wine` (Wine's locale data, Japanese era).

2026-11-14 (UWP, Wine eba27020): `dlls/kernelbase/version.c`: package records are read from the user's catalog, then
from the machine's framework catalog `%ProgramData%\WineExplorer\appx-catalog` (a machine record counts only when it
declares a framework; no application is published through it); family enumeration lists both. Written by the
`uwp-frameworks` setup component (`tests/uwp/frameworks`); U1.3 still passes on x64 and x86.

2026-11-15 (UWP, Wine e863e73a): `dlls/twinapi.appcore`: `core_view.c` (launch arguments also implement
`ILaunchActivatedEventArgs2`, `IActivatedEventArgsWithUser`, `IPrelaunchActivatedEventArgs`,
`IApplicationViewActivatedEventArgs`, `IViewSwitcherProvider`), new `user.c` (`Windows.System.User` of the process
user), `application_view.c` (`GetForCurrentView` gives the view thread's `ApplicationView`; `IApplicationViewStatics3`),
`private.h`, `Makefile.in` (imports `bcrypt`, `user32`); IDL: `windows.applicationmodel.activation.idl` (the five
interfaces), `windows.ui.viewmanagement.idl` (`ActivationViewSwitcher`), `windows.ui.notifications.idl`
(`TileActivatedInfo` and `ILaunchActivatedEventArgs2`, which need the notification types). Values from Windows 11
(`tests/uwp/xaml/cx-probe`, LaunchProbe.cpp); the tests of the four modules using these headers pass on x64 and x86.

2026-11-15 (UWP, Wine 22af9251): `dlls/wintypes/main.c`: `IPropertyValue` `GetRuntimeClassName` gives
`Windows.Foundation.IReference`1<T>` (`IReferenceArray`1<T>` for arrays) and `GetTrustLevel` gives `BaseTrust`
(both were stubs, upstream too). .NET Native reads the class name to unbox a value received as Object: without it the
Store Calculator failed reading its application resources. `tests/wintypes.c` checks every scalar and array type;
passes on Windows 11 x64 and x86 and on Wine x64 and x86.

2026-11-15 (UWP, Wine f50b362a): `dlls/windows.globalization`: new `font_group.c`
(`Windows.Globalization.Fonts.LanguageFontGroup`: the recommended fonts of a language by script, as 64-bit Windows 11
gives them; unknown tags fail with `ERROR_NOT_FOUND`; no default constructor), `classes.idl`, `main.c`, `private.h`,
`Makefile.in`; new `include/windows.globalization.fonts.idl`, and `FontWeight`, `FontStretch`, `FontStyle` in
`include/windows.ui.text.idl`. The Store Calculator creates a group at launch. Windows' 32-bit side gives older font
choices than its 64-bit side, so `tests/globalization.c` checks what both agree on; passes on Windows 11 x64 and x86
and on Wine x64 and x86.

2026-11-15 (UWP, Wine 1fab56f6): `dlls/windows.globalization/calendar.c`: a calendar's time zone offset uses
`SystemTimeToTzSpecificLocalTimeEx` (B13, Wine c20ad9b7) instead of the non-Ex function, keeping the dynamic time
zone's yearly rules; the globalization tests pass unchanged on x64 and x86.

2026-11-15 (UWP, Wine f140b080): `dlls/twinapi.appcore`: new `title_bar.c` (`CoreApplicationViewTitleBar`: the
view is never extended into the title bar, so the metrics are those Windows 11 gives before the window shows, height
0, no insets, not visible, no `LayoutMetricsChanged`; `ApplicationViewTitleBar` keeps the colours set), `core_view.c`
(`ICoreApplicationView3`: `TitleBar`, `IsComponent`, `HostedViewClosing`), `application_view.c` (`TitleBar` instead
of `E_NOTIMPL`), `private.h`, `Makefile.in`. Values from the XAML probe on Windows 11; the probe's title bar lines are
the same on Wine. The Store Calculator's `TitleBar` control reads both.

2026-11-15 (UWP, Wine aaa610f4): `dlls/windows.ui.xaml`: new `colors.c` (`Windows.UI.Colors`, the 141 named colours;
null pointer gives `E_INVALIDARG` as on Windows), `main.c`, `private.h`, `classes.idl`, `Makefile.in`, `tests/xaml.c`
(every colour; passes on Windows 11 x64 and x86 and on Wine x64 and x86).

2026-11-15 (UWP, Wine 2337013f): `dlls/twinapi.appcore/application_view.c`: `IApplicationViewInteropStatics`
(`GetApplicationViewIdForWindow`: the id of the ApplicationView of the window's thread; XAML probe: the current view's
id on Windows 11 and Wine).

2026-11-15 (UWP, Wine 0a4975cf): `dlls/twinapi.appcore`: new `user_activities.c`
(`UserActivityRequestManager.GetForCurrentView`: one manager per view thread, `ERROR_NOT_FOUND` off a view's thread,
as on Windows 11; `UserActivityRequested` accepted, never raised), `classes.idl`, `main.c`, `private.h`, `Makefile.in`;
new `include/windows.applicationmodel.useractivities.idl` (the request path and the `UserActivity` types it names) and
`include/windows.ui.shell.idl` (`IAdaptiveCard`). XAML probe lines identical on Windows 11 and Wine.

2026-11-15 (UWP, Wine a2356079): `dlls/windows.storage.applicationdata/propertyset.c`: `Lookup` of a key never set
gives null with `S_OK`, not `E_BOUNDS`, for settings containers and composite values, as on Windows 11 (XAML probe);
`tests/data.c` checks it on a composite value (passes on Windows 11 x64 and x86 and on Wine). The Store Calculator
reads its theme setting this way.

2026-11-15 (UWP, Wine 19df3184): `dlls/windows.globalization/main.c`: `ILanguageStatics` on the Language factory
(`IsWellFormed`: BCP-47 syntax; `CurrentInputMethodLanguageTag`: the keyboard layout's language), `Makefile.in`
(imports `user32`), `tests/globalization.c` (well-formed and malformed tags; passes on Windows 11 x64 and x86 and on
Wine).

2026-11-15 (UWP, Wine 9b95bce0): `dlls/windows.globalization`: new `number_formatter.c`
(`Windows.Globalization.NumberFormatting.DecimalFormatter`: formatting, parsing and options as measured on Windows 11,
140 values identical on Windows and Wine), `classes.idl`, `main.c`, `private.h` and `calendar.c` (`languages_from_iterable`
shared), `Makefile.in`, `tests/globalization.c` (passes on Windows 11 x64 and x86 and on Wine); new
`include/windows.globalization.numberformatting.idl` (DecimalFormatter's interfaces). The Store Calculator formats its
display with it.

2026-11-16 (UWP, Wine def374cb): `dlls/windows.globalization`: new `identifiers.c` (the static classes
`Windows.Globalization.CalendarIdentifiers` and `ClockIdentifiers`: the calendar and clock names), `classes.idl`,
`main.c`, `private.h`, `Makefile.in`, `tests/globalization.c` (every name; passes on Windows 11 x64 and x86 and on
Wine); `include/windows.globalization.idl` (their four statics interfaces and two classes). The Store Calculator's
LocalizationSettings asks for CalendarIdentifiers before it builds the calculator view model.

2026-11-16 (UWP, Wine 367fdd43): `dlls/twinapi.appcore`: `user.c` (the statics of `Windows.System.User`: GetFromId
and GetDefault give the one user object of the process, another or no id gives none; CreateWatcher and FindAllAsync
are stubs), new `policies.c` (`Windows.Management.Policies.NamedPolicy` with the one policy applications are seen to
read, Education/AllowGraphingCalculator, unmanaged, as Windows 11 reports it), `classes.idl`, `main.c`, `private.h`,
`Makefile.in`, `tests/twinapi.c` (passes on Windows 11 x64 and x86 and on Wine); `include/windows.system.idl`
(IUserStatics, IUserStatics2, IUserWatcher and their types), new `include/windows.management.policies.idl`,
`include/Makefile.in`. The Store Calculator reads that policy for the launching user to build its navigation menu.

2026-11-16 (UWP, Wine 6b11d97c): `dlls/windows.ui/accessibilitysettings.c`: `AccessibilitySettings` add_HighContrastChanged
accepts a handler on a thread with a core window and fails with ERROR_NOT_FOUND on another, as Windows 11 does
(remove succeeds); the event is never raised. It returned E_NOTIMPL, and the Store Calculator's title bar subscribes
when it loads. `tests/uisettings.c` (passes on Windows 11 x64 and x86, apart from two older IAgileObject checks that
fail there, and on Wine).

2026-11-16 (UWP, Wine eb2a8335): `dlls/windows.ui/uiviewsettings.c`: `UIViewSettings` UserInteractionMode is the mouse,
as a Windows 11 desktop reports it (it returned E_NOTIMPL; the Store Calculator's title bar reads it when it loads);
`tests/uisettings.c` (through IUIViewSettingsInterop.GetForWindow; passes on Windows 11 x64 and x86 and on Wine).

2026-11-16 (UWP, Wine 2dd64423): `dlls/wintypes`: new `diagnostics.c` (the `Windows.Foundation.Diagnostics` logging
classes Windows keeps in WinRtTracing.dll: LoggingChannel, LoggingActivity, LoggingFields, LoggingOptions and
LoggingChannelOptions; no tracing session listens on Wine, so a channel is never enabled and its events go nowhere;
names, ids and options are kept as Windows 11 reports them, including the id a channel derives from its name),
`classes.idl`, `main.c`, `private.h`, `Makefile.in` (imports bcrypt), new `tests/diagnostics.c` (passes on Windows 11
x64 and x86 and on Wine); new `include/windows.foundation.diagnostics.idl` (these classes' interfaces), `include/Makefile.in`.
The Store Calculator's telemetry builds LoggingFields when it sets its mode.

2026-11-16 (UWP, Wine 3fdfa06d): `dlls/wintypes/diagnostics.c`: `Windows.Foundation.Diagnostics.AsyncCausalityTracer`
(every trace is accepted and goes nowhere, as the logging channels; TracingStatusChanged is never raised), `classes.idl`,
`tests/diagnostics.c` (passes on Windows 11 x64 and x86 and on Wine); `include/windows.foundation.diagnostics.idl` (its
statics, event arguments and enumerations). The .NET Native runtime asks for it when an application starts.

2026-11-16 (UWP, Wine 43ebe826): `dlls/twinapi.appcore`: new `memory.c` (`Windows.System.MemoryManager` and its
reports, as Windows 11 reports them to a process without a resource policy: the commit charge against the system's
commit limit, a usage level only for a packaged process, the limit events never raised), `classes.idl`, `main.c`,
`private.h`, `Makefile.in`, `tests/twinapi.c` (passes on Windows 11 x64 and x86 and on Wine); `include/windows.system.idl`
(MemoryManager's statics, reports and event arguments). The .NET Native runtime asks for it when an application starts.

2026-11-16 (UWP, Wine 0845ed03): `dlls/twinapi.appcore/application_view.c`: `IApplicationView4` (ViewMode;
IsViewModeSupported true for default and compact overlay, false for spanning, as Windows 11 answers; TryEnterViewModeAsync
keeps the core window topmost in compact overlay; TryConsolidateAsync a FIXME returning false); new `async.c` (a completed
`IAsyncOperation<boolean>`), `private.h`, `Makefile.in`. No conformance test (a view needs a core window); checked
with the XamlProbe package (`tests/uwp/xaml/cx-probe`, its "view mode" line matches Windows). The Store Calculator asks
IsViewModeSupported when it sets its mode; without it the view model is never made.

2026-11-16 (UWP, Wine 41c7bf93): `dlls/windows.ui/window.c`: the thread that creates a CoreWindow is made per-monitor
DPI aware first (`SetThreadDpiAwarenessContext`), as the thread and the window of a packaged application are on Windows
(measured with the XamlProbe package: awareness 2). Wine's server only reparents windows of the same awareness
(ERROR_INVALID_STATE_TRANSITION, 5023), so another window of the process could not be made a child of the CoreWindow, which
a XAML host inside it needs. Checked with the XamlProbe ("core window DPI awareness" line: awareness 2 on both; Wine's
window and thread contexts are not equal as Windows' are, which nothing depends on) and the Store Calculator.

2026-11-16 (UWP, Wine f0f972f8): `dlls/windows.ui/dispatcher.c`: `GetIids` of the CoreDispatcher, its asynchronous action
and the idle arguments (they returned E_NOTIMPL, which .NET Native turns into an exception when it wraps the object, as it
does for the action `Dispatcher.RunAsync` returns). `tests/corewindow.c` passes on Wine x64 and x86.

# Shared administrator policy and sysrun.conf reader (2026-11-16)

Branch `codex/refactor-admin-conf-wine` (uncommitted; reviewer builds and tests):

- New `include/wine/wex_sysrun_conf.h`, listed in `include/Makefile.in`: header-only Unix reader with root-owned,
  non-writable ancestors, no symlink traversal or extended access ACLs, a root-owned regular single-link file,
  bounded reads through EOF, metadata recheck, a strict limit below 4096 bytes, complete lines and no duplicate
  keys (including keys the caller does not request). Per-key ABSENT/VALUE/INVALID results; missing files stay
  ABSENT for optional consumers, but administrator policy requires a valid file. Account-name grammar and the
  effective administrator-group rule are shared here: absent key defaults to sudo; invalid/unsafe file denies all.
- `server/sysrun.c`, `server/sysrun.h`: replace the local parser with the shared reader, load group/machine_root
  from one snapshot and document the per-key results.
  `dlls/ntdll/unix/sysrun.c`: read group and machine_root from one shared-reader snapshot.
- `server/accounts.c`: use the same reader for sysrun.conf and the common name/admin-group policy; retain the
  existing protected accounts.map/domain-groups reader and NSS membership checks.
- `server/registry.c`: use the common administrator-group policy, including fail-closed protection checks before
  the Domain Admins path. An unsafe file no longer falls back to sudo.

WineExplorer consumers: wex-sysrun and wexgpstore use the same header; wex-is-admin exposes `--print-group` for
provisioning, and PAM/components use its membership mode. Native reader regression tests compile the actual caller
functions in isolation; the existing server fixture also checks the unsafe-file token shape. Runtime/build
verification is deferred to the reviewer; static checks alone do not prove either.
2026-11-17 (UWP, Wine 3a81db3e): `server/uwp_context.c`, `server/uwp_context.h`, `dlls/combase/roapi.c`: the class table
of a package context also holds the classes of the package's framework dependencies, so `RoGetActivationFactory` finds
a class a framework package declares (WinUI 2's `XamlControlsXamlMetaDataProvider`). The server reads the records the
package's `dependency` lines name from the machine catalog (`C:\ProgramData\WineExplorer\appx-catalog`; only a record
with `framework 1` counts), takes their `class` lines with the paths made absolute (directory of the dependency plus
the relative path) and appends them after the package's own classes; a class the package declares is never taken from a
dependency, a dependency that is missing, malformed or would take the table beyond 256 KiB is left out (at most 16
dependencies). combase uses a table path that starts with `X:` as it is. Framework records written by the
`uwp-frameworks` component now carry the `class` lines of the package's in-process servers (from its manifest).
Design: `docs/uwp/DESIGN_DEPENDENCY_CLASSES.md`. The U1.0 fixture (14 context checks) passes on x64 and x86; the Calculator
run no longer logs the 107 to 150 `Failed to find library` lines for `XamlControlsXamlMetaDataProvider`.

2026-11-17 (UWP, Wine 44e495fa, d75ca729, a672e1bb, 47e9920c; on Wine development): runtime classes the Store Calculator asks for, each in the DLL that
already serves its neighbours, with interface definitions written in widl style from the public API metadata:
`dlls/windows.ui` (`systemnavigation.c`, `fontweights.c`; `include/windows.ui.core.idl`, `include/windows.ui.text.idl`):
`Windows.UI.Core.SystemNavigationManager` (back button visibility and BackRequested handlers of the process's view; the
event is not raised) and `Windows.UI.Text.FontWeights`; `dlls/threadpoolwinrt` (`timer.c`, `timer_statics.c`,
`private.h`; `include/windows.system.threading.idl`): `Windows.System.Threading.ThreadPoolTimer` on the system thread
pool, test in `tests/threadpool.c`; `dlls/windows.applicationmodel` (`limitedaccess.c`;
`include/windows.applicationmodel.idl`): `Windows.ApplicationModel.LimitedAccessFeatures` (always Unavailable), test in
`tests/model.c`; `dlls/windows.globalization` (`date_time_formatter.c`, `number_formatter.c`, `main.c`, `private.h`, `classes.idl`;
`include/windows.globalization.datetimeformatting.idl`, `include/windows.globalization.numberformatting.idl`,
`include/Makefile.in`): `Windows.Globalization.DateTimeFormatting.DateTimeFormatter` and
`Windows.Globalization.NumberFormatting.CurrencyFormatter` (over NLS; GetIids and GetRuntimeClassName of the formatters
and factories implemented), tests in `tests/globalization.c`. Verified on x64 and x86 in the owned U1 guest.

2026-11-17 (UWP, Wine 01fdc9a8, cf34eb4c; on Wine development): `dlls/twinapi.appcore`: `Windows.ApplicationModel.DataTransfer`
`Clipboard` (bridged to the Win32 clipboard for text and HTML), `DataPackage`, `DataPackageView`, the property sets,
`StandardDataFormats` and `HtmlFormatHelper` (`clipboard.c`, `datapackage.c`, `datapackage_props.c`, `async_value.c`,
`hstring_vector.c`, `boxed_string.c`, `htmlformathelper.c`, `standarddataformats.c`; the interfaces were already in
`include/windows.applicationmodel.datatransfer.idl`), test in `tests/datatransfer.c`; `Windows.UI.ViewManagement.ViewModePreferences`
(`view_mode_preferences.c`) and `Windows.System.Launcher` (`launcher.c`: LaunchUriAsync and LaunchFileAsync through
`ShellExecuteW`; `ILauncherStatics` added to `include/windows.system.idl`, its options parameters typed IInspectable
because `LauncherOptions` is not defined), test in `tests/viewmode.c`; `Makefile.in` delay-imports shell32. Verified on
x64 and x86 in the owned U1 guest; the existing `twinapi` test (134 checks) still passes on both. With these the
Calculator's Standard mode and Settings page run without a missing Wine class (7 + 5 = 12 again). Not yet:
`UserActivityChannel`, `JumpList`, `JumpListItem`, bitmap and storage-item data of a data package, clipboard history.

# Group Policy: NoFileAssociate (2026-11-17)

- `dlls/shell32/openwith.c`, `shell32_main.h`: `SHELL_FileAssociationsRestricted()` reads the Policies\Explorer value
  `NoFileAssociate` (user's hive, then the machine's) each time it is asked, because `SHRestricted` caches a value for
  the life of the process and reads only the user's hive, so a policy refresh would not count. The Open With dialog
  then drops the registration flags and hides "Always use the selected program".
- `dlls/shell32/shlview_cmenu.c`: the Change... button of a file's properties is hidden under the same policy.

# Display source links are repointed, not their targets (2026-11-17, Wine 3bb6ae41)

- `dlls/win32u/sysparams.c` (`reg_create_link_key`, used twice in `write_source_to_registry`): when the volatile link
  key `Control\Video\{gpu}\NNNN` exists already, it is opened with `OBJ_OPENLINK` and its `SymbolicLinkValue`
  rewritten. The old fallback created it with `REG_OPTION_OPEN_LINK`, which `NtCreateKey` ignores (as on Windows), so it
  opened the link's target: the new link value went into the old source key and the link kept pointing at the old
  source. **Unconditional**. Found on an image with session 0 and enforced elevation, where the volatile
  machine keys outlive a user's server: the greeter's prefix update (no display) left a 1024x768 `Default` source, and
  the logon screen then had two stacked monitors and drew below the visible screen (black screen, a blue bar).

# No launcher warning for session 0's own programs (2026-11-17)

- `dlls/ntdll/unix/sysrun.c` (`sysrun_launcher_usable`): a non-root process on a root-owned prefix (session 0's
  own programs on the machine root) returns FALSE before the "the prefix ... is not ~/.wine" warning. Those programs
  never use the launcher, and the line was printed at every boot (`journalctl -u wex-session0-services`) and read as
  a fault. Only with the launcher installed, as before.

# An elevated token of the default type needs no elevation (2026-11-17, Wine 0f6cb784)

- `dlls/kernelbase/process.c` (`is_elevation_required`) and `dlls/shell32/shlexec.c` (`is_elevated_token`, was
  `is_full_token`): with an elevation helper configured, a token whose `TokenElevation` is TRUE (a Full one, and one
  of the default type holding the Administrators group: LocalSystem, the built-in Administrator) starts a
  `requireAdministrator` program and a `runas` directly, as on Windows. Before, only a Full token did, and LocalSystem
  in session 0 was refused (B36). Without a helper (stock behavior) nothing changes.

2026-11-17 (UWP, Wine 4b3ed43b and bcb62ad5): `dlls/twinapi.appcore`: new `user_activity.c` (`UserActivityChannel`,
`UserActivity`, `UserActivityVisualElements`, `UserActivityAttribution`, `UserActivityContentInfo`,
`UserActivitySession`: the channel keeps the activities published in the process; the JSON forms and the session
history need a timeline and are not implemented), `jumplist.c` and `jumplist_vector.c` (`Windows.UI.StartScreen.JumpList`
and `JumpListItem`: SaveAsync keeps the list of the process, LoadCurrentAsync builds a new one from it),
`device_capabilities.c` (`KeyboardCapabilities`, `MouseCapabilities`, `TouchCapabilities` from the system metrics),
`display_request.c` (`Windows.System.Display.DisplayRequest`: counted requests, `SetThreadExecutionState`),
`static_factory.c` (one factory type for classes with statics, and a helper for objects with one interface),
`async_action.c` (an `IAsyncAction` that is done when made), `async_value.c` (operations for `UserActivity` and `JumpList`).
`include/`: new `windows.ui.startscreen.idl` (JumpList only) and `windows.system.display.idl`; `windows.devices.input.idl`
gets the three capability classes; `windows.applicationmodel.useractivities.idl` gets the channel, `IUserActivity2` and
`3`, the factories, statics and the corrected `IUserActivityAttribution` (it had the properties of a later contract
mixed in). Tests `activities.c` and `capabilities.c` (x64 and x86); behaviour measured on Windows 11
(`tests/uwp/ua-batch`). **Unconditional**: new classes only, no stock behaviour changes; the IDL and registration parts
fit upstream Wine.

# The service manager maps generic rights before its access check (2026-11-17, Wine bb08d101)

- `programs/services/rpc.c` (`check_client_access`): the requested mask is mapped with `MapGenericMask` and the
  manager's or the services' generic mapping before `AccessCheck`, which takes specific rights only. A
  `GENERIC_READ` or `GENERIC_ALL` open was refused for everybody while checks are enforced (B37). Only with an
  elevation helper configured, as the check itself.

2026-11-17 (UWP, Wine fcf9871d): `dlls/twinapi.appcore`: new `http_client.c` (`Windows.Web.Http.HttpClient`: the object, `IClosable`
and the filter factory; the requests and the default headers fail with E_NOTIMPL), `include/windows.web.http.idl` (the
`IHttpClient` and `IHttpClientFactory` layouts with `IInspectable` pointers where the contract has the response types).
Test in `capabilities.c` (x64 and x86). **Unconditional**: a new class only.

# Safe Mode with session 0: each session's SafeBoot\Option (2026-11-17, Wine 1ec69563)

- `programs/wineboot/wineboot.c` (`create_safeboot_option_key`): `SafeBoot` is opened for reading only (created when
  missing, as before), and `Option` is created or deleted by its full path. With session 0, `SafeBoot` is session
  0's and `Option` a key of each session (`wine/wex_session0.h`): a session's wineboot asked session 0 for
  `KEY_ALL_ACCESS` on `SafeBoot`, was refused, and never wrote `Option`, so its programs saw a normal start in Safe
  Mode (B33). Without session 0 nothing changes.

# Service size queries through session 0 (2026-11-17, Wine c382c972)

- `programs/services/forward.c`: a call with no buffer (a size query) passes a one-byte buffer to session 0, as
  sechost does: the NULL out buffer of size 0 was refused by the client stub as a NULL reference, so
  `QueryServiceObjectSecurity(h, ..., NULL, 0, &needed)` failed with `ERROR_INVALID_ADDRESS` instead of
  `ERROR_INSUFFICIENT_BUFFER` (Office 2016's MSI ended with 1603). The same for the forwarded enumerations,
  `QueryServiceConfig2W`, `QueryServiceStatusEx` and `EnumDependentServicesW`. Only with session 0.

2026-11-17 (UWP, Wine b3370991): `dlls/twinapi.appcore`: new `power_manager.c` (`Windows.System.Power.PowerManager`: the
battery, supply, energy saver, charge and discharge values from `GetSystemPowerStatus`; the changed events are accepted
and never raised); `include/windows.system.power.idl` gets the statics and the `EnergySaverStatus` and
`PowerSupplyStatus` enums. Test in `capabilities.c` (x64 and x86). **Unconditional**: a new class only.

2026-11-18 (UWP, Wine branch claude/uwp-appcapability): `dlls/twinapi.appcore`: new `app_capability.c` and `async_status.c`
(`Windows.Security.Authorization.AppCapabilityAccess.AppCapability`: Create, CreateWithProcessIdForUser, CheckAccess,
RequestAccessAsync and the user and display message as Windows 11 gives them to an unpackaged desktop application (every
capability Allowed, an empty name or process id 0 E_INVALIDARG; measured with `tests/uwp/ua-batch/capprobe.cpp`);
AccessChanged accepted and never raised; the two RequestAccessForCapabilities methods return E_NOTIMPL). The module
and its tests define `WINDOWS_FOUNDATION_UNIVERSALAPICONTRACT_VERSION` 0xf0000 for `IAppCapability2`. Test in
`capabilities.c` (x64 and x86). **Unconditional**: a new class only.

2026-11-18 (UWP, Wine branch claude/uwp-appcapability): `dlls/twinapi.appcore`: new `settings_classes.c` (`EducationSettings`,
`PlatformDiagnosticsAndUsageDataSettings`, `AssignedAccessSettings`, `DiagnosticsSettings`, `ApplicationDataManager`,
`PenDevice`: the answers of Windows 11 to an unpackaged desktop application, measured with
`tests/uwp/ua-batch/noiseprobe.cpp`; the diagnostics level is Basic and not used to tailor experiences because Wine has no
telemetry; the manager gives the data of the process's own package only); new `include/windows.management.core.idl`;
`windows.system.profile.idl`, `windows.system.userprofile.idl` and `windows.devices.input.idl` get the interfaces.
Test `settings.c` (x64 and x86). **Unconditional**: new classes only.

2026-11-18 (UWP, Wine 1fdd6ee0): `dlls/windows.networking.connectivity/network_information.c`:
`ConnectionProfile::GetConnectionCost` (was E_NOTIMPL; the Store Calculator's currency page asks for it when it opens)
returns a `ConnectionCost` of an unrestricted connection (`NetworkCostType_Unrestricted`, not roaming, not over or
approaching a data limit). Test in `tests/connectivity.c` (x64 and x86). **Unconditional**.

2026-11-20 (Wine claude/msi-product-broker): `dlls/ntdll/unix/loadorder.c` `get_load_order`: outside the system directory a program (no `IMAGE_FILE_DLL`) mapped as a module is loaded native-first and skips the vendor heuristic, so a Microsoft `setup.exe` is not replaced by WineExplorer's builtin `setup.exe` when a program reads its version resource (`GetFileVersionInfoSize` gave 1812; Copilot's `copilot_setup.exe --uninstall` exited 1000000004). **Unconditional**; `kernel32/tests/module.c` `test_program_not_replaced_by_builtin` (a copy of a program named like a builtin, mapped as an image resource, must keep its own resource; it has no Microsoft version resource, so it does not exercise the vendor heuristic itself; that was verified by the Copilot removal in the lab).

2026-11-20 (Wine claude/service-profile-sd, B56): `server/registry.c`, default key descriptors for the service accounts' profiles: `key_get_sd` gives `HKU\S-1-5-19` and `S-1-5-20` (and `_Classes`) full control for that account (also the server's user, SYSTEM and Administrators), ahead of the user-tree default; `\Registry\User` itself is readable by Users (no create right); `check_create_subkey` lets a token whose user is S-1-5-18/19/20 create its own profile key below User (and no other key); with a system role server the three profile keys are created at start, enforced or not. Only keys of the User tree that had a default descriptor are affected; explicit descriptors are not touched. Office 2016's licensing service (NetworkService) failed on `RegOpenKeyEx(HKCU/HKU)` without it. No new test yet (verified by the Office 2016 install and a saved Word document in the lab, and the full suite).

2026-11-21 (Wine claude/service-profile-sd): `dlls/advapi32/security.c` `SetSecurityInfo` (and so `SetNamedSecurityInfo`): `SE_SERVICE` sets the DACL through `SetServiceObjectSecurity` (programs/services already kept it); it used to log "unimplemented type 2, returning success" and change nothing. Office's licensing service `osppsvc` is given its permissions this way by its installer (WiX secure objects), so after a restart a standard user could not start it (`SERVICE_START` denied, error 5) and `osppc` `SLOpen` failed with 0x80070005 (B56, found in the lab). Only the DACL is set; owner, group and SACL of a service are ignored with a FIXME. Test in `dlls/advapi32/tests/service.c`.

2026-11-21: the `dlls/sppc` licensing back end (license store, key records, policy contexts, plug-in registration, OSPP router) and the related headers were removed again; they live in a separate project. `dlls/sppc` is back to `SLRegisterEvent` and `SLUnregisterEvent`.

2026-11-21 (Session 0, review fixes, Wine 827f123a and before):
- `server/registry.c`: a service account's exception for creating its own profile key does not cover a link
  (`REG_OPTION_CREATE_LINK`).
- `dlls/msisip/main.c`, `msisip.spec`: the compound file's sizes cannot wrap (at most 2^24 sectors, the FAT takes
  nsec * 4 bytes, a chain stops before 1 GiB): a package of 4 GiB or more overflowed a heap buffer in the consent
  window's signature check (SYSTEM). `DllRegisterServer` and `DllUnregisterServer` are exported again.
- `dlls/msi/package.c`, `patch.c`, `msipriv.h`: when the broker froze a file (`WEXELEVATE_DOC_PATH`), another package
  (except the Installer cache's copy of an installed product), another patch, or a transform file is refused.

2026-11-21 (Wine 401183d1): `programs/wscript/main.c`: the host loads its own type library with `LoadTypeLibEx(..., REGKIND_NONE)` instead of `LoadTypeLib`, which registers a library named without a path and so needs write access to HKCR; for a standard user (HKCR is the machine registry on WineExplorer) `wscript`/`cscript` ended with "Script initialization failed" and ran no script (B62). wscript tests 347/347 on both architectures; checked in the lab with Office's `ospp.vbs`.

2026-11-22 (Wine d6e9315e, branch `claude/crypt32-readonly-system-store`): `dlls/crypt32/store.c`
(`CRYPT_SysOpenStoreW`): the local machine's part of the current user's system store (the user's collection of HKCU and
HKLM) is opened read-only (`CERT_STORE_READONLY_FLAG`) and added to the collection without
`CERT_PHYSICAL_STORE_ADD_ENABLE_FLAG`, as on Windows: what a user adds goes to HKCU. It was opened read-write, which a
limited user cannot do for the machine registry, so the HKLM half of the Root store was missing and no root certificate
was trusted: every HTTPS request through winhttp failed with `ERROR_WINHTTP_SECURE_INVALID_CA` (12045, then 12157), and
the token broker's last sign-in step (redeeming the code at `login.microsoftonline.com`) with it. Windows itself still
answers a read-write open of the machine store with access denied (checked as a limited user on the Windows host by the
environment session): that is unchanged. Test: `dlls/crypt32/tests/store.c` (`testUserStoreIncludesMachineStore`: the
user's Root holds the machine Root's certificates). An earlier version of this change (a fallback to read-only in
`CRYPT_SysRegOpenStoreW`, 70ea3107) was reverted in the same branch: Windows does not fall back there.
2026-11-21 (UWP signature check; Wine branches `claude/wintrust-sha256-policy` 3d601306 and `claude/appxsip-registration` c1888008, both on development 401183d1, not merged):
- `dlls/wintrust/softpub.c` (`SoftpubAuthenticode`): the signature hash of the signer certificate was read into 20 bytes
  to look it up in the Disallowed store. For a certificate signed with SHA-256 the call needs 32 bytes, failed, and
  left the policy at FALSE with no error, so `WinVerifyTrust` returned success without judging the chain (a self-signed
  certificate was not `CERT_E_UNTRUSTEDROOT`; the consent window called such a signer verified). The buffer is 64 bytes
  and a certificate whose hash cannot be had is not on the list.
- `dlls/wintrust/softpub.c` (`SOFTPUB_VerifyImageHash`, 698e3eb7 on the same Wine branch, found by session 0's security
  review): the SIP of the subject was asked only for the SIP-information digest type, and every other type except PE
  images returned success with a FIXME, so the PKCS #7 of any trusted signed file put into a package's signature file
  verified. The SIP is asked for every subject that is not a PE image, and where none can be asked the digest is
  rejected (`TRUST_E_BAD_DIGEST`). Two subjects keep passing unverified, as before (cb42677e, after the second
  review): a cabinet with the cabinet digest type, and a catalog, told by their SIP GUID (their digests are not
  implemented, B70; a catalog's content is a CTL, not indirect data). Every other subject is verified by its SIP or
  rejected. Wine's wintrust tests (softpub, register, crypt, asn) pass.
- `loader/wine.inf.in`: `appxsip.dll` (`src/dlls/appxsip`, the signature provider of `.appx` and `.msix` packages) is in
  the registered DLLs, next to `msisip.dll`.

2026-11-22 (Wine 9a4e20d2): `dlls/msi/custom.c` `msi_install_through_broker` (WineExplorer's own function): the package, the `/l` log file and the working directory go to the elevation broker by their Z: paths (`wine_get_unix_file_name`), because the elevated msiexec runs in the machine root, whose C: is not the limited user's; a package on the user's C: was refused with exit code 2 (B67).

2026-11-22 (Wine 17d2276c): `server/registry.c`: the default descriptors of the user tree (`key_get_sd`, and those of hives session 0 loads) give RESTRICTED (S-1-5-12) KEY_READ with CONTAINER_INHERIT_ACE, as Windows' `HKU\<sid>` does, so a process with a restricted token (a sandbox) can read its user's settings (B71).

2026-11-22 (UWP, Wine branch `claude/uwp-machine-apps`, from development 3b16984b): packages installed for every user (`wexappx install --all-users`, `docs/uwp/SIGNATURE_CHECK.md`).
- `server/uwp_context.c` (`find_package`, `uwp_context_from_aumid`): the application of an AUMID is looked up in the user's
  catalog, and when that has no package of the family, in the machine catalog (`C:\ProgramData\WineExplorer\appx-catalog`,
  until now read only for the dependencies of a package); the record is read from the catalog that found it. The error of
  the first lookup is cleared when the second finds the package. The machine catalog is written by administrators only.
- `dlls/kernelbase/version.c` (`package_record_read`): a record of the machine catalog counts as a package (the `framework`
  line was required and the applications of the record were dropped); the package APIs see packages installed for every
  user in the same family and enumeration code as before.

2026-11-22 (UWP, Wine branch `claude/uwp-machine-apps`, B70): `dlls/wintrust/crypt.c` (`CryptSIPVerifyIndirectData`, was a stub that failed for every subject; new `WINTRUST_VerifyCabDigest`) and `dlls/wintrust/softpub.c` (`SOFTPUB_VerifyImageHash`): the Authenticode digest of a cabinet is computed and compared. The algorithm was found by trying the signed cabinets of the host against their signatures: the hash of the file from its start up to the signature (the file must end there), without the four reserved bytes at 4, `cbCFHeader` (36) and the header reserve area (40, `cbCFHeader` bytes, which holds the offset and size of the signature). `softpub.c` no longer lets a cabinet pass unverified: the SIP of the subject is asked whatever the type of the data in the signature is. Catalogs still pass unverified (their content is a CTL). Fixtures: `tests/uwp/signature/fixtures-cab`, `tamper-cab.py`, `expected-cab-windows.txt` (signtool and `sigtest.exe` on Windows 11), `lab-helpers/cab-run.sh` (Wine x64 and x86 give the Windows answers; the one difference is that Wine does not name the signer of a bad digest, as for packages). Wine's wintrust tests (crypt, softpub, asn, register) pass.

2026-11-22 (UWP, Wine branch `claude/uwp-machine-apps`): the compatibility gate is decided by the server too. `server/registry.c` (`uwp_compatibility_enabled`, new; reads `HKCU\Software\WineExplorer\Shell\UwpCompatibility` of the token user: exactly the DWORD 1 turns it on), `server/security.h` (declaration) and `server/token.c` (`set_token_package` answers `STATUS_NOT_SUPPORTED` while the gate is off). Until now only `twinapi.appcore` read the value, so a process that called `NtSetInformationToken(TokenWinePackage)` itself got a package context with the gate off. `tests/uwp/u1_0/context-negatives.c` has four checks more (wrong value, wrong type and absent value are refused by the server, and the refusals leave no context); the U1.0 fixture passes on x64 and x86 (18 context negatives). The value is read in the server that handles the request: right for a process of the user's own session; a token of another user asked through session 0 reads that user's hive as session 0 holds it.

2026-11-22 (UWP, Wine branch `claude/uwp-machine-apps`): `Windows.ApplicationModel.AppService.AppServiceConnection` in `dlls/windows.applicationmodel` (`appservice.c`, new; `main.c`, `private.h`, `classes.idl`, `Makefile.in`) and `include/windows.applicationmodel.appservice.idl` (new, with `include/Makefile.in`): the class the Microsoft Store constructs at start. The properties, events and `Close` work; no provider is hosted, so `OpenAsync` answers `AppServiceUnavailable` and `SendMessageAsync` a response with the status `Failure` (both operations are complete when made). A test in `tests/model.c` (x64 and x86). `docs/uwp/STORE_APP.md` says what a real service needs.

2026-11-22 (UWP, Wine branch `claude/uwp-machine-apps`): `Windows.Foundation.Collections.ValueSet` in `dlls/wintypes` (`propertyset.c`, `main.c`, `private.h`, `classes.idl`): the class was declared in the IDL and had no implementation. It is the `PropertySet` of upstream Wine with a second factory and class name (the two share `multi_threaded_map`); `GetIids`, `GetRuntimeClassName` and `GetTrustLevel` of that object, stubs that returned `E_NOTIMPL`, now answer (a managed projection asks for the class name). `MapChanged` is still `E_NOTIMPL`, and the values are not restricted to the kinds a ValueSet may hold. A test in `tests/wintypes.c` (13 checks, x64 and x86).

2026-11-22 (UWP, Wine branch `claude/uwp-machine-apps`): `Windows.UI.ApplicationSettings.AccountsSettingsPane` and `IAccountsSettingsPaneInterop` in `dlls/windows.ui` (`accountssettings.c`, `vector.c`, `private.h`, `main.c`, `classes.idl`, `Makefile.in`; new `include/windows.ui.applicationsettings.idl`, `include/windows.ui.popups.idl` (the command interface only), `include/accountssettingspaneinterop.idl`, `include/Makefile.in`; `include/windows.security.credentials.idl` gains `IPasswordCredential` and the class `PasswordCredential`, declared, not implemented). The accounts pane object model: a pane for each thread (`GetForCurrentView`) and for each window (the interop `GetForWindow`), `AccountCommandsRequested` with event arguments the handler fills (the four command lists, `HeaderText`, deferrals, honoured for up to 10 s), the command classes and their factories (`WebAccountProviderCommand`, `WebAccountCommand`, `CredentialCommand`, `SettingsCommand` with `AccountsCommand`). `Show`, `ShowAddAccountAsync`, `ShowManageAccountsAsync` and the user and window variants raise the event and complete: **no pane is drawn**, so an application that waits for the system's pane to show and for a command to be invoked does not get it. `WebAccountInvokedArgs` and the deprecated `SettingsPane` family are not implemented. Reused: the type-pruned vectors of `windows.applicationmodel/vector.c` (copied; originally from `windows.media.speech`) for the command lists. Test `tests/accountssettings.c` (166 checks, x64 and x86; not run on Windows; the test file now owns `initguid.h` of the test module).

2026-11-22 (UWP, Wine branch `claude/uwp-machine-apps`, found by running Windows App SDK applications, `docs/uwp/WINAPPSDK.md`):
- `dlls/elscore` (new module, `configure.ac` and `configure`, `include/elscore.h` taken from the public-domain mingw-w64 header): `MappingGetServices` returns an empty service list, `MappingFreeServices` and `MappingFreePropertyBag` succeed, `MappingRecognizeText` and `MappingDoAction` are `E_NOTIMPL`. Windows' Notepad imports the library.
- `dlls/bcp47mrm` (new module, with a test): `IsWellFormedTag` of Windows 11's library, the other 16 exports are stubs. The rules are RFC 5646's syntax with what Windows 11 does differently (checked with 113 tags on Windows: a language is two or three letters, at most one extended language subtag, a tag is at most 84 characters (76 pass, 85 fail on Windows; the limit between is assumed)).
- `dlls/wintypes/guidhelper.c`, `include/windows.foundation.idl`: `Windows.Foundation.GuidHelper` (`IGuidHelperStatics`). A test in `tests/wintypes.c`.
- `dlls/kernelbase/version.c`, `kernelbase.spec`, `kernel32.spec`: `PackageFamilyNameFromFullName` (was a stub); the catalog record size of the package APIs is 1 MiB (it was 256 KiB).
- `server/uwp_context.h`: the largest catalog record is 512 KiB (64 KiB) and the largest class table of a context 1 MiB (256 KiB): the Windows App Runtime framework declares 1033 activatable classes.

2026-11-22 (Wine 5959d2d0, branch `claude/wintrust-catalog-v2` 83c1540a; B74):
- `dlls/wintrust/crypt.c`: version 2 (SHA256) catalogs. A catalog is version 2 when its member list algorithm is
  `szOID_CATALOG_LIST_MEMBER2` (1.3.6.1.4.1.311.12.1.3), whatever `dwPublicVersion` `CryptCATOpen` is given.
  `CryptCATStoreFromHandle` (a stub that aborted the process) returns the catalog's `CRYPTCATSTORE`.
  `CryptCATEnumerateMember` handles version 2 members: the member info (`CAT_MEMBERINFO2`, 1.3.6.1.4.1.311.12.2.3) is
  a context-specific tag whose number selects the subject's SIP ([0] PE image, [1] cabinet, [2] flat file,
  [3] catalog, [4] CTL), the reference tag is the hash in hexadecimal, and a SHA1 tag without indirect data gets the
  indirect data of a flat file with that hash. Member info and indirect data are decoded with wintrust's own
  decoders, not through the registered ones. The reference tag of a version 1 member is its subject identifier string,
  as on Windows. `CryptCATEnumerateCatAttr` and `CryptCATGetCatAttrInfo` (stubs) return the catalog attributes, the
  name-value extensions of the trust list. `CryptCATAdminEnumCatalogFromHash` skips members without indirect data.
  Observed black-box on Windows (x64 and x86) with an Office catalog and hand-built catalogs; new test
  `test_catalog_versions`; Wine's wintrust tests (crypt, softpub, asn, register) pass on x64 and x86.
- `include/mscat.h` (`CRYPTCATSTORE`, `CryptCATStoreFromHandle`), `include/wintrust.h` (`CAT_MEMBERINFO2`,
  `CAT_MEMBERINFO2_OBJID`), `include/wincrypt.h` (`szOID_CATALOG_LIST`, `_MEMBER`, `_MEMBER2`).

2026-11-22 (Wine, branch claude/wbemprox-compsys): `dlls/wbemprox` (`builtin.c`, `compsys.c`, `wbemprox_private.h`, `Makefile.in`): `Win32_ComputerSystem` gets `DNSHostName`, `PartOfDomain`, `Workgroup`, `Name` as its key, `Domain` (the DNS name from HKLM\Software\WineExplorer\Domain\Name, else the NetBIOS name) and `DomainRole` from `NetGetJoinInformation` (they were fixed: `WORKGROUP`, 0), and the methods `Rename`, `JoinDomainOrWorkgroup` and `UnjoinDomainOrWorkgroup` (the new `compsys.c`), which call `NetRenameMachineInDomain`, `NetJoinDomain` and `NetUnjoinDomain`; `wbemprox` imports `netapi32` for it. Without the join engine behind those functions they answer as before (not supported); for a rename outside a domain `compsys.c` loads `wexhost.dll` from system32 only (`LOAD_LIBRARY_SEARCH_SYSTEM32`) and calls its `WexHostnameSet` (the host name service, as System Properties does), and falls back to `SetComputerNameEx` when that dll is absent. `IWbemServices::CreateClassEnum` is implemented (`class.c`: a second enumerator that lists the class names of the namespace, `table.c`: `get_table_names`, `services.c`); with a superclass it lists nothing, as the classes have no hierarchy; the class objects it returns answer `Get("__CLASS")` only. `GetObject` of a class path (no key) no longer runs the whole query for a table flagged `TABLE_FLAG_SLOW_FILL` (`CIM_DataFile`, `Win32_Directory`, whose `fill` walks every fixed drive): `exec_class_query` builds the class object on one blank row (`query.c`, `table.c`, `services.c`, `builtin.c`), so `GetObject("CIM_DataFile")` returns at once instead of after a disk walk; instance queries are unchanged. Docs: docs/POWERSHELL.md. The new `mi.dll` (`src/dlls/mi`) is a project module, not a change to stock Wine.

2026-11-22 (Wine aeb4419c, branch `claude/crypt32-readonly-system-store` d6e9315e; B75): `dlls/crypt32/store.c`
`CRYPT_SysOpenStoreW`: the machine's part of a user's system store (a `CERT_SYSTEM_STORE_CURRENT_USER` open, which
also returns the `LOCAL_MACHINE` store of that name) is opened with `CERT_STORE_READONLY_FLAG` and added to the
collection without `CERT_PHYSICAL_STORE_ADD_ENABLE_FLAG`: a limited user, who cannot write the machine registry, still
gets the machine's trusted roots, and what a user adds goes to the user's store. Before, the machine part was opened
read-write, failed for a limited user and was left out, so HTTPS failed in the machine prefix. An explicit read-write
open of the machine store is still refused (error 5), as on Windows. Observed black-box on Windows as a non-elevated
user (`scripts/rootstore-probe.c`). Test `testUserStoreIncludesMachineStore` in crypt32's store tests (x64 and x86).

2026-11-22 (Wine e3cc91ee, branch `claude/crypt32-shared-certs` 81518812; B79): `dlls/crypt32/store.c`
(`CRYPT_SysRegOpenStoreW`, the system store enumeration) and `dlls/crypt32/rootstore.c` (the root sync) open
`Software\Microsoft\SystemCertificates` with `KEY_WOW64_64KEY`: the stores are shared between the 32-bit and 64-bit
registry views, as on Windows. Redirected, a 32-bit program had a copy of its own that only a 32-bit process able to
write the machine registry filled, so a limited user's 32-bit programs trusted no root on the system tier.

## Wine 11.22 merged into development (2026-11-22)

Wine 9f8c4ae4 (Release 11.22) merged into development (base 86e2f5af), branch `claude/merge-11.22`: merge aaf13667 and
fix-up 0fed4aa9, then later upstream picks (the Tahoma bitmap strike series 2520107a..f2ba6fa4, 3832d550 and 7f5ecb95
foreground loss, 77bf09aa key repeats, f90e1feb display mode invalidation, d87fb2f5 relocated PE image info; head
1c1bac3d). Conflicts and how they were resolved:
- `server/protocol.def`, generated headers: upstream's `set_file_info` replaces `set_named_pipe_info`, `set_fd_eof_info`,
  `set_mailslot_info` and `set_fd_completion_mode`; our `get_pipe_caller_binding` kept; headers regenerated with
  `tools/make_requests` (protocol 986).
- `server/named_pipe.c`: FilePipeInformation goes through `pipe_end_set_file_info`. Bridged pipes (WexSession0) answer it
  as before, because both sides hold ordinary pipe ends. The bridge object has no handle and refuses with
  OBJECT_TYPE_MISMATCH. The client end now also needs FILE_WRITE_ATTRIBUTES (upstream).
- `server/fd.c`: upstream's disposition-based `open_fd` and `open_file_or_dir` (no Unix write access needed for
  attributes), opening through `sysrun_open` / `sysrun_mkdir`. The e1s profile parent and descriptor checks are kept, and
  so is replacing a link on EACCES (FILE_OVERWRITE_IF, or FILE_SUPERSEDE with write-data access).
- `server/mapping.c` (d87fb2f5): the PE image info's base is the mapped base, set before our `sysrun_main_image`.
- `dlls/dxgi/swapchain.c`: wined3d reports minimised windows (upstream af38a86c); dxgi still checks a minimised
  composition target itself.
- `dlls/msi/custom.c`: the elevation broker path kept, plus x86_64 emulation for custom action servers (a1e2ee08).
  `dlls/msi/package.c`: `msi_package_file_is_machine` kept, unused `get_product_version` removed.
- `dlls/shell32/shellpath.c`, `dlls/userenv/userenv_main.c`: upstream's service-account profiles; our E1S13
  managed-profile branches kept under `WEX_E1S13_HKU_TEST`.
- `dlls/shell32/shlview.c`: our keyboard verbs kept; upstream's duplicate clipboard key handler dropped.
- `programs/services/tests/service.c`: includes merged.
- Fix-up: upstream's `SystemTimeToTzSpecificLocalTimeEx` / `TzSpecificLocalTimeToSystemTimeEx` replace ours (B13), our
  test kept as `test_TzSpecificLocalTimeEx_dynamic`; a duplicate `hr` in `wined3d_swapchain_present` removed.

ASLR: 11.22 randomizes dll and exe bases and virtual allocations (04e28911, e3b2abfe, 8eb8dd99, 0c1230b9, 5ab6d627).
Nothing in WineExplorer assumes fixed bases (broker and dialog recognition use the file's device and inode; the PE cache
and prefetch work on file content and relocate after mapping). Each wineserver picks its own dll base, so session 0 and
user sessions differ.

2026-11-22 (Wine 0857cc04, branch `claude/samss-first` efb328b7; B76): `programs/services/services.c`
(`compare_service`): the services that always run (`always_started`: SamSs, a demand-start service, B44) sort before the
auto-start services, so lsass runs before a service whose start-up loads a security package. Sorted by start type, SamSs
came after the automatic services, and Office Click-to-Run, registering NTLM for its RPC server, asked for it while the
auto-start list held the startup lock, waited out the 3-second lock timeout and went without NTLM (no API endpoint, so
Word's App-V layer failed). `programs/services/rpc.c` (`svcctl_StartServiceW`): a service that runs is answered with
ERROR_SERVICE_ALREADY_RUNNING without waiting for the startup lock, as on Windows. Wine's advapi32 service tests pass
(x64 777, x86 795 checks).

2026-11-22 (Wine f51530f4, branch `claude/wininet-listen-timeout`): `dlls/wininet/internet.c`: `INTERNET_OPTION_LISTEN_TIMEOUT` (11) is
accepted by `InternetSetOption` on a handle (the value is checked for its size and not used) and without a handle, instead
of failing with `ERROR_INTERNET_INVALID_OPTION` (12009) after "Option 11 STUB". Copilot's sign-in library sets it after the
account's answer and then shows its error page with that code (tag 53u4r). Test: `dlls/wininet/tests/internet.c`
(`test_listen_timeout_option`).

2026-11-23 (Wine 0ea11056, 9ab267df and df980993 on claude/merge-11.22, branch `claude/wam-answer-shape`):
`dlls/windows.security.authentication.web.core` (`account.c`, `broker.c`, `map.c`, `private.h`; `map.c`: the string map's
`GetView` returns a read-only `IMapView` of the same map, it was `E_NOTIMPL`) and `include/wine/tokenbroker.h`
(a WineExplorer DLL, listed for the stock tree's sake): the token broker's answer carries the response WebAccount's
Properties (a new reply field, `TOKENBROKER_REPLY_ACCOUNT_PROPERTIES`, as pairs); `IWebAccount2::get_Properties` returns
them (it was `E_NOTIMPL`); the account's state is `WebAccountState_None` for the `consumers` authority and `Connected`
for any other, as Windows answers for a Microsoft account (measured with a probe on Windows, docs/WAM_BROKER_DESIGN.md).
Tests: `tests/web_core.c` (the broker's test provider, run by `tests/wam/run-broker-tests.sh`): the account id, state
and properties, the batch form body, `MATS`, process-scoped `FindAccountAsync`, a brokered request for another client id
and Nested App Authentication.

2026-11-23 (Wine 5261fa8c on df980993, branch `claude/wam-answer-shape`): a review of the same DLL, no new behaviour
for programs except the first item. HSTRINGs made from string literals no longer count the terminator (the provider
error's `ErrorMessage` had an embedded NUL; a test checks its length); the string map has a lock (the broker client
reads a request's maps on a thread-pool thread) and lazily made maps go through `map_hstring_get`; the private
`hstring_copy` functions give way to `WindowsDuplicateString`; `WebTokenRequest` uses `DEFINE_IINSPECTABLE`; one
`consumers` check (`authority_is_consumers`, `provider_is_consumers`); the broker client gives up at once when
`tokenbroker.exe` cannot start and range-checks the reply's status; `wine/tokenbroker.h` names the `FIND_ACCOUNT`
statuses (`TOKENBROKER_ACCOUNT_FOUND`, `_NONE`); the tests put back the user's `HKCU\Software\Wine\WebAuthentication`
values instead of deleting the key.

2026-11-23 (Wine 1c45c251 on 5261fa8c, branch `claude/wam-answer-shape`): the same DLL. The result lists are views of
Wine's generic `IVector<IInspectable *>` (`vector.c`, copied from `windows.devices.enumeration`) and so are `IIterable`;
`include/windows.security.authentication.web.core.idl` declares `IVector<WebTokenResponse *>` and
`IVector<WebAccount *>`. A token request is read into the broker's message when the call is made; the pipe is
overlapped, with a limit of a minute (silent) or eleven minutes (interactive). `WebAccount.SignOutAsync` and
`SignOutWithClientIdAsync` go to the broker (`IAsyncAction` from `windows.media.speech`'s `async.c`; `wine/tokenbroker.h`:
an empty client id means the client ids the calling process has used); `InvalidateCacheAsync` is a completed action
(the cached token is not dropped). `DEFINE_IINSPECTABLE` for the remaining forwarding interfaces.

2026-11-22 (UWP, Wine branch `claude/uwp-machine-apps`): `dlls/profapi` (`main.c`, new; `profapi.spec`, `Makefile.in`): ordinal 114 has the signature `LONG (const WCHAR *family, void *reserved, const WCHAR *subkey, DWORD access, HKEY *key)`, deduced from a logged call of the Windows App Runtime, and answers `ERROR_FILE_NOT_FOUND` after logging its arguments. See `docs/uwp/WINAPPSDK.md`.

2026-11-22 (UWP, Wine branch `claude/wait-completion`, from `claude/uwp-machine-apps`): `NtCreateWaitCompletionPacket`, `NtAssociateWaitCompletionPacket`, `NtCancelWaitCompletionPacket`: a hand merge of Wine merge request 6911 (Zhiyi Zhang, CodeWeavers, LGPL-2.1+, seven patches, not merged upstream): `server/completion.c` (the packet object, queue and wake-up), `server/protocol.def` and the generated `include/wine/server_protocol.h`, `server/request_trace.h`, `server/request_handlers.h`, `server/{async,directory,fd,file,object,process,thread}.[ch]`, `dlls/ntdll/unix/sync.c`, `dlls/ntdll/ntdll.spec`, `signal_arm64ec.c`, the regenerated `ntsyscalls.h`, `dlls/wow64/sync.c`, `include/winternl.h` and the ntdll tests. Adapted to this tree: `object_params`, designated `object_ops` and `wine_server_alloc_object_attributes`. The Windows App Runtime's UI libraries call these. See `docs/uwp/PRIOR_ART.md`.

2026-11-23 (UWP, Wine branch `claude/staterepository`, found by running Notepad of the Windows App SDK, `docs/uwp/WINAPPSDK.md`):
- `server/completion.c`, `server/thread.c`: fixes to the wait completion packets (the port of merge request 6911): the packet is initialised after allocation, it holds the sync object whose queue it is on, the wake loop is safe against removal, an object without a wait state is refused (`STATUS_INVALID_PARAMETER_3`). Wine 0e5c3352.
- `server/completion.c` (`completion_wait_satisfied`): a wait completion packet taken by a thread already waiting in `NtRemoveIoCompletion` can be associated again; it stayed marked as queued, and the next `NtAssociateWaitCompletionPacket` failed with `STATUS_INVALID_PARAMETER_1` (UWP, 2026-11-27). CoreMessagingXP re-arms its packets every round, among them the one on its DispatcherQueueTimer. Test `test_rearm_wait_completion_packet` in `dlls/ntdll/tests/file.c`: Wine x86_64 3215 / i386 3225 file tests and Windows 11 x64 3227, 0 failures. Wine branch `claude/waitpkt-rearm` 51bb1a35.
- ALPC (`server/alpc.c`, `server/protocol.def` with the generated `include/wine/server_protocol.h`, `server/request_handlers.h`, `server/request_trace.h`, `dlls/ntdll/unix/alpc.c`, `dlls/wow64/syscall.c`, `server/directory.c`): `NtAlpcConnectPort`, `NtAlpcAcceptConnectPort`, `NtAlpcSendWaitReceivePort`, `NtAlpcDisconnectPort` and `NtAlpcImpersonateClientOfPort` were stubs. The server now keeps the message queues of a connection port and of the two communication ports of each connection; requests, replies, datagrams, the connection request and answer, the port closed message and the context attribute follow what Windows 11 does (test `dlls/ntdll/tests/alpc.c`, 0 failures on Windows 11 and on Wine, x64 and x86; `tests/uwp/alpc/alpc-probe.c` prints the raw behaviour). `\RPC Control`, the directory of the connection ports of Windows, is a new root directory. Server protocol version 987. Not implemented: views, handle and security attributes of messages, completion lists. Wine abf3d5e1. `CoreMessagingXP.dll` of the Windows App Runtime hosts its registrar in the process and needs this.
- `dlls/ntdll/alpc.c`, `ntdll.spec`, `include/winternl.h`: `NtAlpcQueryInformation`, the basic information class only (Wine 41b441a5).
- `dlls/twinapi.appcore/static_lifetime.c` (new), `core_application.c`, `private.h`, `Makefile.in`: `IStaticLifetime` of `Windows.ApplicationModel.Core.CoreApplication` and its collection, the process-wide map of the factories of C++/WinRT classes with static lifetime (Wine 372efb0c).

2026-11-23 (UWP, Wine branch `claude/staterepository-11.22`): ALPC security (`server/alpc.c`, `dlls/ntdll/unix/alpc.c`, `dlls/ntdll/alpc.c`, `ntdll.spec`, `include/winternl.h`, protocol): the connect right is checked against the DACL of the port; impersonation needs the flag of the connection port, takes the token of the sender at send time (only for a message sent with a security attribute) and uses the named pipes helper `token_impersonation_level`; `NtAlpcCreateSecurityContext` and `NtAlpcDeleteSecurityContext` are semi-stubs. The Windows measurements are in docs/uwp/WINAPPSDK.md.

2026-11-23 (UWP, Wine branch `claude/staterepository-11.22`, found by running Notepad of the Windows App SDK, `docs/uwp/WINAPPSDK.md`):
- `dlls/coremessaging/coreui.c` (new, `coremessaging.spec`, `Makefile.in`): `CoreUICreate` and the interfaces behind it (semi-stubs that log), measured on Windows 11 (`tests/uwp/alpc/coreui-probe.c`).
- `dlls/bcp47mrm/main.c`, `bcp47mrm.spec`, test: `GetDistanceOfClosestLanguageInList`.
- `dlls/windows.storage.applicationdata/appdatapaths.c` (new), `classes.idl`, `main.c`, `private.h`, `Makefile.in` (shell32 delay import), `tests/data.c`, `include/windows.storage.idl`: `Windows.Storage.AppDataPaths` (IAppDataPaths, IAppDataPathsStatics).

2026-11-23 (UWP, Wine branch `claude/staterepository-11.22`): `dlls/kernelbase/version.c`, `kernelbase.spec`, `dlls/apisetschema/apisetschema.spec`, `dlls/kernelbase/tests/process.c`: `IsDeveloperModeEnabled` and the API set `api-ms-win-appmodel-unlock-l1-1-0` (Wine 467e205d).

2026-11-23 (UWP, Wine branch `claude/staterepository-11.22`, Notepad of the Windows App SDK, `docs/uwp/WINAPPSDK.md`):
- `dlls/windows.ui/compositor_stub.c` (new), `classes.idl`, `main.c`, `private.h`, `Makefile.in`: logging stubs of `Windows.UI.Composition.Compositor` and `WindowsUdk.Foundation.Metadata.ApiInformation` (Wine cb1807e8).
- `dlls/ntdll/rtl.c`, `ntdll.spec`: `NtQueryWnfStateData`, `RtlSubscribeWnfStateChangeNotification`, `RtlUnsubscribeWnfStateChangeNotification` stubs; every state reads as never published (8b238aa3).
- `dlls/d2d1/factory.c`, `d2d1_private.h`: the factory answers {6f72c0a2-6db7-46e9-9b62-b58a23f4928b} with an object of logging methods; Windows 11 answers it (`tests/uwp/alpc/d2dqi-probe.c`) (c12abecc).
- `server/alpc.c`, `dlls/ntdll/unix/alpc.c`, `dlls/wow64/wow64_private.h`, `dlls/ntdll/tests/alpc.c`: a datagram a server sends to its own connection port arrives without the context attribute (ValidAttributes 0, null port context), as on Windows 11 (`tests/uwp/alpc/alpc-selfdg.c`); the 32-bit conversion copies the context structure when it is allocated (b0e6fed4).
- `dlls/dcomp/device.c`, `dcomp.spec`: export 1040, `DCompositionCreateSharedVisualHandle`, first a logging stub that returned E_NOTIMPL; superseded by the `HRESULT (HANDLE *)` form that returns an event handle.

2026-11-23 (UWP, Wine branch `claude/c2r-packagemanager` on f1f7317c, Office Click-to-Run, `tests/uwp/alpc/pm-probe.c`):
- `dlls/appxdeploymentclient` (`package.c`, `options.c`, `stage.c`, `async.c`, `async_private.idl`, `vector.c`, `private.h`, `main.c`, `classes.idl`, `Makefile.in`), `include/windows.management.deployment.idl`: every `FindPackages*` returns an empty list; `StagePackageOptions` (class and `IStagePackageOptions`), `IPackageManager6`, `PackageVolume` (properties) and two enums are declared; the Uri calls of `IPackageManager`, `IPackageManager2` and `IPackageManager6` install the package through `wexappx` in an `IAsyncOperationWithProgress` (38e3d1f0, 5a087cc3). Staged means installed for the user; file Uris only.

2026-11-23 (UWP, Wine branch `claude/staterepository-11.22`, Office Click-to-Run, `tests/uwp/alpc/pm-probe.c`):
- `dlls/appxdeploymentclient` (`stage.c`, `package.c`, `private.h`, `Makefile.in` now imports advapi32): `IPackageManager6::ProvisionPackageForAllUsersAsync` runs `wexappx install --all-users` on the package file the family was installed from (remembered in `HKCU\Software\WineExplorer\Appx\SourcePackages` by the Uri calls); the broker's consent and the signature check stay wexappx's, development mode is never passed; an unknown family or a missing file ends in `ERROR_NOT_FOUND`, a package already installed for all users is success.

2026-11-30 (session 0, Wine branch `claude/b229-model-test`, B229):
- `dlls/appxdeploymentclient/package.c`: `AddPackageAsync` returns E_INVALIDARG for `DeploymentOptions_DevelopmentMode` (Windows' answer, measured by windows.applicationmodel's model test) instead of starting an install.
- `dlls/windows.applicationmodel/tests/model.c`: the PackageManager test follows `FindPackages*` succeeding (todos on the results removed); the empty list is a todo_wine check with a skip naming the stub; `RegisterPackageAsync` (E_NOTIMPL) is a todo_wine check where the registration test ends, so the process no longer dies before the file's later tests.

2026-11-23 (UWP, Wine branch `claude/staterepository-11.22`, Windows App SDK):
- `dlls/dcomp/device.c`, `dcomp.spec`: `DCompositionCreateSharedVisualHandle` (export 1040) is `HRESULT (HANDLE *)` and returns an event handle; the device answers {d14b6158-...} and {28d6ad3d-...} with the IDCompositionDesktopDevice interface, as Windows 11 does.

2026-11-23 (UWP, Wine branch `claude/staterepository-11.22`, Windows App SDK / Notepad):
- `dlls/user32/misc.c`, `user32.spec`: `GetWindowBand` (band 1 for every window) and the export 2574 (a BOOL for a window handle, FALSE), both measured on Windows 11.

2026-11-23 (UWP, Wine branch `claude/staterepository-11.22`, Windows App SDK / Notepad):
- `dlls/twinapi.appcore/user_activities.c`, `tests/activities.c`: the factory of `UserActivityRequestManager` answers IUserActivityRequestManagerInterop (GetForWindow); new test.

2026-11-23 (UWP, Wine branch `claude/staterepository-11.22`, Windows App SDK / Notepad):
- `dlls/win32u/window.c` (`apply_window_pos`): the owner hint "any window below the top left corner" is found with `window_from_point( ..., FALSE )` instead of `NtUserWindowFromPoint`, so no WM_NCHITTEST is sent to the application from inside SetWindowPos (Windows does not; it re-entered Microsoft.UI.Input and failed fast).

2026-11-23 (UWP, Wine branch `claude/staterepository-11.22`, Windows App SDK / Notepad):
- new `dlls/msspellcheckingfacility` (registered in `configure.ac`, `loader/wine.inf.in`) and `include/spellcheck.idl`: the spell checker factory (CLSID_SpellCheckerFactory); it supports no language (IsSupported FALSE, CreateSpellChecker E_INVALIDARG). Notepad asks for it and failed fast with "class not registered".
- `dlls/bcp47langs`: `GetApplicationLanguages` (the languages of the user) and `LanguageListAsMuiForm` (the list unchanged) replace stubs; the Windows App Runtime calls both at startup.

2026-11-23 (Wine d77d8065, 1c7939e1, tests 2458bf14 and 7b49b5fe, branch `claude/wam-broker-pipe-check`, B86):
`dlls/windows.security.authentication.web.core/broker.c`: the client accepts the token broker's pipe only from a server
that runs `tokenbroker.exe` from system32 or syswow64 (`QueryFullProcessImageNameW`), not in an AppContainer, with a
normal user's token (medium integrity or above, not restricted); a failed query refuses. Before, the user's SID alone was
checked, and a sandboxed process of the user could create the pipe before the broker. Defence in depth: the image check
means something only where the machine tree belongs to wexsys, and Wine's sandboxes share the Unix user. Tests:
`tests/web_core.c` (`test_broker_impostor`: a low integrity impostor that reads the request, and the real broker started
with a low integrity token; the suite requires the client's warning for the second).

2026-11-23 (Wine 37c2f716, test bcc5cdda, branch `claude/netapi32-lockout-forever`, B88): `dlls/netapi32/netapi32.c`
(`NetUserModalsGet` level 3): a stored lockout duration of 99999 minutes or more (a security template's
`LockoutDuration = -1`) reads back as forever (`0xffffffff`), as 0 already did. Test: `tests/access.c`
(`test_lockout_forever`, Wine only: the key is WineExplorer's).

2026-11-23 (Wine 3a6d3f8d, branch `claude/vprot-sparse`): `dlls/ntdll/unix/virtual.c` (`fill_page_vprot`, new, used
by `set_page_vprot` on 64-bit): when a range of the page protection table is set to 0, its whole host pages are given
back with `madvise(MADV_DONTNEED)` instead of being written with zeros (Linux, ranges of at least 16 pages of table,
that is 256 MB of address space; otherwise, and if `madvise` fails, `memset` as before). The table holds one byte per
page, so a 1 TB reservation needs 256 MB of it: every Chromium and Edge renderer reserves about 1.3 TB (the V8 sandbox)
and kept about 340 MB of zero-filled table resident, which a release wrote again. Renderers now hold about 40 MB of
anonymous memory instead of about 430 MB (`docs/PREFETCH_SERVICE.md`, section 10). Test: `dlls/ntdll/tests/virtual.c`
(`test_large_reservation`: 64 GB reserved, pages committed across 4 GB table blocks, decommitted, released and reserved
again; measured on Windows 11, one `todo_wine` for the region size after a full decommit, which Wine already reported
split before this change).

2026-11-24 (UWP, Wine branch `claude/staterepository-11.22`, Windows App SDK / Notepad):
- `dlls/dxgi/factory.c`, `dxgi_private.h`, `tests/dxgi.c`: `RegisterAdaptersChangedEvent` and `UnregisterAdaptersChangedEvent` follow Windows 11 (measured by Integration): a per-factory list of (cookie, duplicated event handle), cookies from 1; NULL event or cookie and the same event twice give DXGI_ERROR_INVALID_CALL, a bad handle E_OUTOFMEMORY, an unknown or repeated cookie DXGI_ERROR_NOT_FOUND; the event is never signaled; the factory releases what is left. New test `test_factory_adapters_changed_event`. The composition engine of the Windows App Runtime logs a failure when the registration fails.
- `dlls/dcomp/device.c`, `tests/dcomp.c`: the device answers `{6b556968-2d25-11e2-99f6-8bc36088709b}` with its own interface. Slot 8 is implemented for the caller on Wine, not measured on Windows 11; the call shape observed at the caller is (event handle, 0, 0, a pointer), and Windows 11 build 26300 answers that slot differently. FrameworkUdk of the Windows App Runtime asks for it in `DCompPrivates_SetCommitCompletionEvent` and calls slot 8 with the commit completion event (traced with a logging object; Windows answers S_OK). The event is duplicated and signaled when `Commit` returns successfully; the other slots return E_NOTIMPL. Without the interface the composition engine logs a failure and shuts down.
- `dlls/coremessaging/coreui.c`: session slot 13 of the CoreUI session returns S_OK like slot 12; the runtime's newer start-up path (UniversalApiContract 19 or higher) calls it and fails fast on an error.
- `dlls/dcomp/device.c`, `tests/dcomp.c`: rework after review. (1) The private interface of the visuals `{2c4eef28-...}` is the visual itself (Windows 11: same pointer as IUnknown and IDCompositionVisual2, shared reference count, also on version-1 devices); its methods are further slots of the visual's vtable (`struct dcomp_visual_ext_vtbl`), slots 40 and 41 are `stdcall (iface, one pointer)` returning S_OK (measured: 8 bytes removed on 32-bit Windows, no visible effect), every other private slot raises the stub exception because its argument count is not known (a guessed stdcall stub corrupts the i386 stack). The same holds for the unmeasured private methods of the desktop device and the commit interface. (2) Method 46 of the desktop device is `stdcall (iface, DWORD *)` and stores the id of the newest completed batch, 0 here (measured: one argument, the other registers of an x64 trace are not arguments). (3) Slot 8 of the `{6b556968}` interface is `(iface, HANDLE, void *)`; Windows 11 build 26300 answers it differently (E_INVALIDARG for a handle); the slot is implemented for the caller on Wine, not measured on Windows 11; Commit signals the event also when it fails. (4) Shared visuals: the list holds no reference, an entry is per handle and device and goes when the last holder releases the visual (no device leak, no visual of another device in a target). Tests extended; probes `dcomp-visualpriv-probe.cpp`, `dcomp-vslot32.cpp`, `dcomp-dslot32.cpp`, `dcomp-dslot32b.cpp`.
- `dlls/win32u/input.c`, `win32u.spec`, `win32syscalls.h`, `dlls/wow64win/user.c`, `include/ntuser.h`, `dlls/win32u/tests/win32u.c`: `NtCreateCompositionInputSink(block, &sink)`, `NtQueryCompositionInputSinkLuid(sink, &luid)` and `NtCloseCompositionInputSink(sink)`, the per-window input sinks of the Windows App Runtime (Microsoft.InputStateManager.dll), implemented from Windows 11 measurements (`tests/uwp/alpc/sink-probe.c`, `sink-probe2.c`, `sink-probe3.c`, `sink-pops32.cpp`; the block sizes 0xe8 and 0x38 come from `sink-probe3.c`: a buffer ending at an inaccessible page fails for 0xe7 bytes and works for 0xe8, and the windows have to sit at offsets 16, 0x48, 0x80 and 0xb8): 8, 8 and 4 bytes of arguments on 32-bit Windows; a 0xe8-byte block of a size (not checked) and four entries of kind (0..2) and window; the windows must be windows of this process (not NULL, destroyed or the desktop window: STATUS_INVALID_PARAMETER; another process: STATUS_ACCESS_DENIED); a stable LUID per sink; STATUS_INVALID_HANDLE and STATUS_OBJECT_TYPE_MISMATCH for bad handles; the handle is INVALID_HANDLE_VALUE after a failed create. What a sink does in the window system is not known: a sink is an event object here (NtQueryObject says "Event", Windows says "Composition"), remembered in a list so the other calls know it; a handle closed with NtClose instead of the close call stays in the list until its value is reused. 32-bit callers get STATUS_NOT_IMPLEMENTED (the layout of their block is not known). Without the syscalls the Windows App Runtime aborts at start-up.

2026-11-24 (UWP, Wine branch `claude/staterepository-clean`, on development 3ca6a4b7, review by Session 0 and Integration; WineExplorer branch `claude/uwp-clean`): the Windows App Runtime (Notepad) work in ten commits: dxgi adapters-changed events (69b8d591), the spell checker factory and bcp47langs (78fa2d6c), user32 GetWindowBand and ordinal 2574 (751f3645), twinapi.appcore GetForWindow interop (b9ea1e06), the win32u owner hint (5cfe525a), dcomp private interfaces, shared visuals, method 46 and the commit-event interface (192a5b5e), CoreUI session slot 13 (bba34727), the composition input sink syscalls (1f1edefb, with the basis of the block sizes in fe5760b6) the review fixes (e322b315) and the test that is the basis of the owner hint change (2d6f4a0c). The entries above (the ones that name no hash of their own) describe these commits.

2026-11-24 (Wine 7c95637d, branch `claude/dcomp-glass-shape-2`): translucent DirectComposition popups. Chromium 159 and
Edge 157 draw their popups (the restore bubble, the app menu) as glass sheets (`DwmExtendFrameIntoClientArea` with -1
margins) whose child window is a DirectComposition target with premultiplied alpha. Nothing blended that alpha, so they
showed a black box around themselves, and a popup that another one had covered stayed blank.
- `dlls/dwmapi/dwmapi_main.c`: a top-level window given a negative margin gets the property `__wine_dwm_sheet` (removed
  by non-negative margins), with or without `DwmAlpha`; the margins are traced.
- `dlls/wined3d/swapchain.c` (`dcomp_update_shape`, `dcomp_shape_region`, `dcomp_queue_shape`, `dcomp_shape_worker`;
  `dcomp_prepare_layers` split out of `swapchain_composite_layers`), `wined3d_private.h` (`dcomp_shape`): at each
  present of a target scene (also at Commit), a target in a sheet whose alpha nothing blends (without `DwmAlpha`, or a
  child-window target, whose GL output has no alpha) gives the sheet a window region from its composed pixels with
  alpha at least one half (rows with equal runs merged; unchanged regions not set again; an empty one never given, nor
  one over a region the application set). A thread pool worker applies the newest region per window without redraw
  (`SetWindowRgn` on another process's window waits for its thread) and asks for the target's frames again. Soft
  shadows are cut; edge pixels are not blended.
- `dlls/dxgi/factory.c`, `swapchain.c`, `dxgi_private.h`: the repaint sink of a composition target is a message-only
  window (`WineDCompRepaintSink`) on a thread of dxgi's own with a message loop (`wine_dxgi_dcomp`), because the
  swapchain's thread (Chromium's compositor thread) handles no messages; the composition window stays with that thread.
  The newest target bound in a top-level window gives it its sink too, so the window's surface flushes (an expose, a
  region change) ask for the frames again. A repaint from the sink thread only copies the target's kept frame
  (`NtUserCallHwnd_PresentClientSurfaces`) and never uses the device: D3D11's immediate context has no lock, and
  presenting from that thread lost Chromium's GPU context. Without the thread, the composition window is its own sink and
  its thread presents the retained frames as before.
- `dlls/win32u/window.c`, `include/ntuser.h` (`NtUserCallHwnd_PresentClientSurfaces`, last in the enum so the other
  values stay): copies the kept last frame of a window's offscreen client surfaces to the window again, under the
  surfaces lock, without the renderer.
- `dlls/winex11.drv/init.c`, `window.c`, `x11drv.h` (`get_x_window_visual`): a DC of another process's window
  (`X11DRV_GetDC`, the old FIXME) and the offscreen client-surface present use the drawable's real visual, so a copy
  between depths converts through XRender: copying Chromium's 24-bit GL client window into a 32-bit glass window was an
  X `BadMatch` that killed its GPU process under `DwmAlpha` (three restarts, then software compositing).
Tests: dcomp and dwmapi 0 failures, dxgi the same 35 failures (display mode tests on Xvfb) with and without the change,
x86_64 and i386. Chromium and Edge browser checks pass with no GPU context loss (22 popup runs before the sink rework
lost the context 3 times, 10 after it none, as the baseline). Verified with screenshots: bubble and menu shaped, the
bubble redrawn after the menu closes, the main window under a closed menu redrawn, DwmAlpha mode no longer crashing.
Not done: soft shadows (they need the child target's alpha in the window, P7b), the Vulkan renderer.

2026-11-24 (Wine c48e53b7 and 72243d62, branch `claude/dcomp-argb`): soft shadows of DirectComposition popups with
composition on (`Composition`, `DwmService`, `DwmAlpha`), with the GL and the Vulkan renderer. The popup's target is a
child window whose GL or Vulkan client window had the 24-bit visual, so the compositor never saw the frame's alpha and
the popup was shaped instead. X11 toolkits make transparent GL and Vulkan windows the same way (a 32-bit visual, the
compositing manager blends it; GLFW's transparent framebuffer, Mesa's X11 WSI); Wayland buffers carry alpha anyway.
- `dlls/winex11.drv/init.c` (`client_surface_wants_argb`), `opengl.c` (`egl_argb_config_for_format`), `x11drv.h`: the
  client window of a DComp target (it has dxgi's repaint sink) in a window with `DwmAlpha` gets the 32-bit visual; for
  GL also an EGL config with that visual and the pixel format's sizes (EGL contexts are made without a config, so they
  draw into either), else the 24-bit visual stays. Such a window gets the property `__wine_dcomp_argb`.
- `dlls/wined3d/swapchain.c` (`dcomp_argb_target`, `dcomp_gl_make_opaque`, `dcomp_shape_root`,
  `wined3d_swapchain_vk_create_vulkan_swapchain`, `swapchain_vk_present`): GL clears what no layer covers to transparent
  and makes opaque layers (`DXGI_ALPHA_MODE_IGNORE`) opaque; Vulkan asks for `VK_COMPOSITE_ALPHA_PRE_MULTIPLIED` (the CPU
  composition is premultiplied; Mesa offers no opaque mode on a 32-bit window), else opaque as before, then inherit.
  Such targets are not shaped. The Vulkan renderer now shapes the others as GL does.
Without `DwmAlpha` nothing changes. Tests: dcomp, dwmapi and opengl32 0 failures, dxgi the same 35 failures (display
mode tests on Xvfb) as before, x86_64 and i386.
Chromium and Edge browser checks pass with composition on (GL: no context loss, no X error), Chromium also with the
Vulkan renderer (lavapipe) with composition on and off. The restore bubble's shadow measured below it: (219,116,11) at
1 px, (244,123,2) at 3 px, page orange at 6 px, the same with GL and Vulkan; without composition shaped as before.
Composition popup runs: one GPU context loss in 18 with GL (Chromium restarted its GPU process and went on; the later 15
runs with Wine's errors logged had none), none in 1 with Vulkan (without composition none).

2026-11-24 (Wine 92674a54, branch `claude/msxml-string-compare`): `dlls/msxml3/xpath.c`, the XPath extension function
`ms:string-compare(string1, string2[, language[, options]])` in namespace `urn:schemas-microsoft-com:xslt`, registered
for MSXML 4.0 and later only (MSXML 3.0 refuses it, also with XPath as its selection language; measured on Windows 11).
It answers -1, 0 or 1 through `CompareStringEx` in the language (the user's locale when empty or absent); option "i"
ignores case, "u" sorts upper case first. Also: `xpath_compile_path_expr` reads a prefixed name (`prefix:local`) as one
name, so a prefixed function call compiles (before, `ms:string-compare(` became the path step `ms`);
`xpath_lookup_function` no longer compares a NULL namespace; `xpath_eval` traces the error code of a failed
expression. Test `test_ms_string_compare` in `dlls/msxml3/tests/domdoc.c`, its 16 cases checked on Windows. Why: Office's
App-V filters its file system metadata with this function, and its failure was B76's E_FAIL.

2026-11-24 (Wine f51581f5, branch `claude/dwrite-collection-race`, from UWP's Notepad work): `dlls/dwrite/main.c`,
`font.c`, `dwrite_private.h`. The factory caches its system font collections without owning a reference; when two
threads raced in `factory_get_system_collection`, one released a reference it never took and freed a collection a
text format still used (riched20's `CreateFontFromLOGFONT` dropped the last reference; a page fault on Notepad's
device thread). The cache is now read and written under the factory's lock, a cached collection is used only while its
count is above 0 (`fontcollection_addref_if_alive`), and `factory_detach_fontcollection` clears the slots under the
same lock. Test `test_system_fontcollection_threads` (dlls/dwrite/tests/font.c): unfixed dwrite dies in it on x86_64
and i386; the font suite passes on both.

2026-11-24 (Wine branch `claude/x0-link-protocol`, X0 of `docs/SESSION0_CROSS_SERVER.md`, its appendix "X0 wire
protocol"): the cross-server protocol on the session link between session 0 and each user's server.
- `include/wine/wex_session0.h`: `WEX_SESSION0_VERSION` 8; X frames (`struct wex_x_header`, magic `WX0X`), the frame
  types, `struct wex_x_epoch`, `wex_x_hello`, `wex_x_open`, `wex_x_granted`, the caps (`WEX_X_MAX_*`) and
  `WEX_X_LOST_SECONDS`.
- `server/session0_x.c`, `server/session0_x.h` (new, LGPL): epochs (pid, start time, nonce), peers per epoch,
  owner-side references (random 64-bit ids bound to the peer, the pinned object, granted rights, the caller's token),
  idempotent release and cancel, level-triggered subscriptions with one notice outstanding, tries that the holder cannot
  cancel, asynchronous calls that belong to the peer and are sent again after a relink of the same epoch (the owner
  replays cached `TRY`/`OPEN` successes up to the holder's low-water mark and gives back an unacknowledged `TRY` success
  when the epoch ends), a fresh start on both sides when a `HELLO`'s `peer_nonce` shows the other side dropped the
  peer, non-blocking sends with a queue per link (the link is always read), and the caps per account (16384
  references, 4096 subscriptions, 256 requests in flight per link, 4 MiB queued; logged at half). `server/Makefile.in`
  lists it and `wex_x0lab.c`.
- `server/session0.c`: a session link carries X frames both ways (`struct session0_socket`'s `x`;
  `x_conn_create` when `SESSION_ID` is granted in session 0 and in `open_session_link` of a user's server; frames,
  `POLLOUT` and the link's end handed to `session0_x.c` in `session0_link_event` and `session_link_event`, which now
  reads messages up to `WEX_SESSION0_MAX_MSG` with `link_receive`); `connect_session0` keeps session 0's pid for its
  epoch; `session0_init` calls `x_init`. New `link_bound_token()`: the only way an X request turns a description into
  a token (`described_token_bound` in session 0, and the description's session must be the link's: the user's
  server's session in session 0, session 0 in a user's server). Lab only: `x0lab_init` at the end of
  `session0_init`, `session0_lab_drop_link`.
- `server/session0.h`: `link_bound_token`.
- `server/token.c`, `security.h`: `token_can_act` (a primary token, or impersonation at impersonation or delegation
  level); `x_describe_token` refuses the others with `STATUS_BAD_IMPERSONATION_LEVEL` before describing.
- `server/inproc_sync.c` (`get_inproc_device_fd`): -1 when `session0_server`, at each call (session 0 never uses
  ntsync, M2).
- `server/wex_x0lab.c` (new, GPL, compiled only with `-DWEX_X0_LAB_TEST` by `scripts/lab/r8-lab-build.sh`): the lab's
  control socket `wex-x0-lab` in each lab server's directory (root only) and the lab object kind, a named counter.
  `server/wex_e1lab.h` declares `x0lab_init` and `session0_lab_drop_link`.
Tests: section `s0_x0` of `scripts/test_sysrun_server.sh` (lab suite), client `scripts/x0lab.py`.

2026-11-24 (Wine branch `claude/eventlog-l1`, L1 of `docs/EVENTLOG_DESIGN.md`, "L1 as built"): the EventLog service.
- `dlls/wevtsvc/wevtsvc.c` (was a stub), `store.c`, `wevtsvc_private.h` (new), `Makefile.in` (imports ntdll): the
  service keeps the logs. Our own pipe protocol (`include/wine/wex_eventlog.h`, new) on
  `\\.\pipe\WexSession0\eventlog` and, in session 0, `\\.\pipe\eventlog`; one thread with an I/O completion port and
  a 16 MiB budget; identification of the caller only; Windows' measured descriptors with `AccessCheck`, a bridged
  caller's SERVICE groups deny-only and its service account masked to a user's rights (E1); per-account caps; record
  streaming for client-made backups and a clear that names the backup's last record (N6); notify requests; the full
  information and a settings reload on the EventLog key's change notification (section 9); files with a CRC32 and
  record-number trailer per record and the load rule that keeps only the valid rising run.
- `server/named_pipe.c` (`pipe_bridge_allowed`): `eventlog` may be opened from a session whose server has a session
  link (N1). New request handler `get_caller_class`.
- `server/session0.c` (the `PIPE` handler): the opener's description becomes a token with `link_bound_token()`
  (account and session of the link) instead of `create_bound_token` (E6); `link_bound_token` marks the token as
  link-bound.
- `server/token.c`, `security.h`: the token's `link_bound` and `link_session` (set by `link_bound_token`, copied by
  `token_duplicate`, cleared in `create_token`); `token_caller_class()`, the one decision of a service's caller
  class (H3: none, user, elevated administrator, system-local). `server/protocol.def`: request `get_caller_class`
  (a pipe server end's client, or a token); generated `server_protocol.h`, `request_handlers.h`, `request_trace.h`.
- `include/wine/wex_caller.h` (new): the class constants and a thin wrapper over `get_caller_class`.
  `include/Makefile.in` lists it and `wex_eventlog.h`.
- `loader/wine.inf.in`: the `EventLog\Security` key by default (section 9).
- `programs/services/services.c` (`default_session_service`): EventLog is no longer a service of every session; a
  session forwards it to session 0.
Tests: section `s0_eventlog` and the `own_prefix` check of `scripts/test_sysrun_server.sh`, the N1 check in `s0_x0`,
`scripts/eventlog-probe.c`, `scripts/eventlog-corrupt.py`.

2026-11-25 (Wine branch `claude/eventlog-l1`, the reviewer's H1 for GPO's accounts service): `accounts_forward`.
- `server/named_pipe.c`: in session 0 only LocalSystem's own primary token (not impersonating) creates instances of
  the pipes `accounts` and `WexSession0\accounts`, which are marked (`pipe_server.reserved`); `accounts` may be opened
  from a session whose server has a session link. New request handler `accounts_forward`: only for a marked
  instance's client that came over the bridge with a link-bound token; the verdict from `token_caller_class`, the uid
  of the link's account. The body is the client's own bytes (the reviewer's A3): a marked instance keeps the client
  message its service last read whole in message mode (`pipe_end.acc_msg`, any other read forgets it), and
  `accounts_forward` names a range of it; each message is forwarded once.
- `server/wex_accounts.c` (new): the call. The helper's request header is built by the server; one SEQPACKET datagram
  on a connection of its own to `/run/wineexplorer/accounts.sock`, whose peer (SO_PEERCRED) must be the uid of
  `helper_user=` in `/etc/wineexplorer/accountsd.conf` (read at each request; a uid, or a name read from `/etc/passwd`
  itself, never through NSS, which could stall the server on a domain member: A1); the reply is awaited in the
  server's loop, at most 15 s; request handler `accounts_result`. `server/Makefile.in` lists it; `session0.h` declares
  `accounts_call_start`.
- Open (the reviewer's A2, `docs/KNOWN_BUGS.md` B114): any LocalSystem process of session 0 may create the reserved
  names, not only wexaccounts; requiring the service's own SID (NT SERVICE\wexaccounts) waits for per-service SIDs in
  Wine's service tokens. Fixed by the entry below (`claude/accounts-service-sid`).
- `server/token.c`, `security.h`: `token_is_link_bound()`. `server/protocol.def`: requests `accounts_forward`,
  `accounts_result`; generated files.
- `include/wine/wex_accounts.h` (new): the helper frame's constants (equal to WineExplorer's
  `src/include/wexaccounts_proto.h`) and the thin wrapper `wex_accounts_forward`, which needs a reply buffer of
  `WEX_ACCOUNTS_MAX_REPLY` bytes so that no reply is lost (A4). `include/Makefile.in` lists it.
Tests: section `s0_accounts` of `scripts/test_sysrun_server.sh`, `scripts/accounts-probe.c`,
`scripts/accounts-fake-helper.py`.

## Shared textures reach a second device without a fence (2026-11-25)

Wine `230e5f7e` on `claude/shared-texture-coherence`, `dlls/d3d11/{device.c,texture.c,d3d11_private.h}`,
`dlls/dxgi/resource.c`, `include/wine/d3dkmt_desc.h`, test in `dlls/d3d11/tests/d3d11.c`
(`test_shared_texture_coherence`). A shared Texture2D (NT handle) is backed by a named file mapping that both devices give
to wined3d as the texture's system memory. Before: the creator wrote its frame into it only at a fence `Signal`, the device
that opened it loaded it at open, a fence `Wait` or a keyed mutex `AcquireSync`, so a reader with none of those (a
compositor, the UWP portal) kept the frame from open time; a texture drawn before `CreateSharedHandle` came out empty
(`wined3d_texture_update_desc` drops the GPU copy). Now: the mapping starts with a header page holding a sequence number;
`CreateSharedHandle` reads the frame drawn so far into the memory first; `ID3D11DeviceContext::Flush` and keyed mutex
`ReleaseSync` write the creator's frame back (staging texture kept per texture) and increment the number; a device that
opened the texture reloads it when the number changed, before a draw, dispatch, copy or command list. Only the creating
device writes back. The DXGI resource alone unmaps the mapping. Not covered: the legacy (non-NT) shared handle, formats of
other than 4 bytes per pixel (both rejected as before), a texture both devices draw to, and a writer that never flushes.
A Flush writes back only after a draw, dispatch, copy, clear, update or resolve was recorded since the last write-back.
Without a fence or keyed mutex an opener can load while the write-back is half done (a torn frame: undefined without
sync). `ReleaseSync` calls Flush while holding the keyed mutex lock, so the device lock nests inside it: never take them
in the other order.

2026-11-25 (Wine branch `claude/accounts-service-sid`, B114, the reviewer's A2): service SIDs, and the accounts pipe
for the accounts service alone.
- `programs/services/services.c`, `services.h`, `rpc.c`: a service's SID type (`ServiceSidType` in its key, set and
  read with `SERVICE_CONFIG_SERVICE_SID_INFO`; stock Wine had a FIXME). An own-process service of a system account
  whose type is unrestricted (or restricted, kept but not write-restricted, a FIXME) gets its SID, NT SERVICE\name
  (`RtlCreateServiceSid`), passed with its account to `ProcessWineCreateServiceToken`. Services in a shared process
  get none yet.
- `dlls/sechost/service.c`: `QueryServiceConfig2A/W` pass the level through.
- `dlls/ntdll/unix/process.c` (`ProcessWineCreateServiceToken`): the account may be followed by the SID.
- `server/protocol.def`: `create_service_token` takes the SID (`VARARG(sid)`); generated files. `server/token.c`,
  `security.h`: `token_create_service_sid()` adds it as a group, enabled, enabled by default and owner (as Windows
  shows a service's own SID); the request accepts only S-1-5-80 with five sub-authorities, from the system role.
- `server/named_pipe.c`: the reserved names also need NT SERVICE\wexaccounts in the creator's token;
  `include/wine/wex_accounts.h`: the service name and its SID's sub-authorities. The accounts service has to be
  registered with SID type unrestricted. This keeps other services' ordinary code off the name; it is no boundary
  against SYSTEM: any SYSTEM process of session 0 may ask `create_service_token` for a token holding
  NT SERVICE\wexaccounts and start a process with it, as on Windows, where SYSTEM is the trusted computing base.
- `include/winsvc.h`: `SERVICE_SID_TYPE_NONE`, `_UNRESTRICTED`, `_RESTRICTED` (missing in Wine).
- `dlls/advapi32/tests/service.c`: the SID type's round trip.
Tests: section `s0_accounts` (a second LocalSystem service with its own SID, wexaccounts without its SID, the service's
token).

## netapi32: Local Users and Groups through the accounts service (2026-11-25)

Addition (Wine `claude/gpo-blankpw`, 2026-11-25): a NULL or empty password in `NetUserAdd` and `NetUserSetInfo` 1003 is a blank
password and goes on the wire as the empty string (docs/BLANK_PASSWORDS.md; it was refused with `NERR_PasswordTooShort`), and
`NetUserAdd` asks for a disabled account in the create request itself (a trailing `u32`).

`dlls/netapi32` (Wine `claude/gpo-lusrmgr`): on a machine that has a session 0, the local-computer calls of `NetUserEnum`,
`NetUserGetInfo`, `NetUserAdd`, `NetUserDel`, `NetUserGetLocalGroups`, `NetUserChangePassword` and all `NetLocalGroup*` are
answered by the accounts service over `\\.\pipe\WexSession0\accounts` (new `wexaccounts.c`, `wexaccounts.h`; the hooks are
three-line `if (...local... && wexa_active())` returns in `netapi32.c`). `NetUserSetInfo` (stock: a stub in the spec) is now
exported, levels 0 (rename), 1, 1003, 1008, 1011. Passwords are hashed in the client (`sha512crypt.c`, SHA-512 crypt over
`bcrypt`, written from the published description and checked against `openssl passwd -6`); the helper only checks the form.
Phase 1 knows two local groups, Administrators and Users. A machine without a session 0 keeps Wine's own behaviour;
the test hooks (Stock=1 forces that on any machine, Pipe names another pipe) are the values `Stock` and `Pipe` of
`HKLM\Software\WineExplorer\AccountsTest`, (the 64-bit view; `Pipe` is honoured only under `\\.\pipe\WexSession0\`, a prefix a session's program cannot create), which only an administrator writes: environment variables are not honoured (the
elevated half of a program has the environment of the limited half, and a pipe served by the limited half would receive a
new password's hash). The pipe is opened with SECURITY_IDENTIFICATION, so a server of it cannot act as the caller. With a
session 0 and the service unreachable the calls give 1722, never the in-memory list (U5); access denied on the pipe is 5.
An empty password is refused (NERR_PasswordTooShort, parm 3) until the owner decides how a blank password should work, and
a list whose total changes between two pages is refused (ERROR_INVALID_DATA). Secrets (hash, key, digests) are zeroed. `Makefile.in` imports `bcrypt`. Test: the netapi
checks of section `s0_accounts_chain` (`scripts/netapi_accounts_probe.c`).

## Menu and tooltip shadows are on by default (2026-11-25)

Wine `eb00215e` on `claude/menu-shadow`, `dlls/win32u/sysparams.c`: the default `UserPreferencesMask` has the
`SPI_GETDROPSHADOW` bit (byte 2, 0x04) set, as on Windows XP; stock Wine has it clear. winex11.drv publishes the setting
as `_WEX_DROPSHADOW` for `CS_DROPSHADOW` windows only when a compositor owns the screen, so without composition nothing
changes on screen; with composition on, menus and tooltips get the compositor's soft shadow. A prefix that already has
`UserPreferencesMask` in its registry keeps its value. Suite section `c4_dwm_menu` checks both modes.

The tooltip class (`dlls/comctl32/tooltips.c`) also gets `CS_DROPSHADOW` (one flag), so tooltips follow the same
setting. The two-column Start menu window class in wexshell (`startmenu_view.c`) has it too. Neither is verified on
screen yet; the chain's `popups` stage will show it.

## A restarted explorer takes over its desktop (B120, 2026-11-25)

Wine `claude/explorer-restart-desktop` (on development `f6ca22d9`). When explorer, the manager of a desktop, dies
while the desktop lives on (other programs still use it), the desktop window stays with no thread. A restarted explorer
then failed in two ways: its desktop-class window became a child of the ownerless one and was refused at `WM_NCCREATE`
(explorer ended at once), and winex11.drv adopted the dead process's X window id (`BadWindow` in `X_CreateWindow`).
On Windows the desktop and the other programs survive and Winlogon starts the shell again (`AutoRestartShell`); this is
the Wine half of that (the session supervisor, `wex_run_shell`, is the WineExplorer half).

- `server/window.c`, `server/user.c`, `server/user.h`, `server/winstation.c`, `server/token.c`, `server/security.h`:
  - The desktop remembers who manages it (the user SID, session and integrity level of the process that created its
    top window) and whether that manager died (`destroy_thread_windows` sets `manager_died` when the thread of the top
    window ends; a service desktop's window detaches the same way, which is why the window station is checked below).
  - A desktop-class `create_window` on such a desktop re-attaches the existing top window (`reattach_desktop_window`):
    thread, desktop and class are the new process's, the shared class locator and window procedure are rewritten, the
    user handle table entry names the new owner thread and process (`set_user_handle_owner`; the clients check it), the
    queue paint counts that `detach_window_thread` took off the old thread are put back, and the handle stays. The
    programs that run on the desktop keep the handle they cached: their parent for top-level windows, what
    `FindWindow` and `EnumWindows` start from. Children, z-order and unlinked windows are untouched. It is refused
    (`STATUS_ACCESS_DENIED`) when the class has a different extra size.
  - Who may take over (`may_take_over_desktop`, `token_may_take_desktop`): the manager died, the desktop is on the
    interactive window station (`WSF_VISIBLE`: the Wayland session's desktop has no virtual or root flag, and a new
    desktop inherits those flags from its creator, so they do not tell), and the caller (its process token, and its
    thread's impersonation token when it has one) has the same user SID and session, at least the recorded integrity
    level, and a token that is neither an AppContainer's nor restricted; the secure desktop only for the system role.
    Anyone else gets `STATUS_ACCESS_DENIED` during the gap. Tested in `c4_dwm_restart`: a Low integrity process, and
    a desktop of another window station, and an AppContainer child (the Chromium sandbox's token; it may be refused by the desktop check before the rule, so it shows the gap is closed, not which check did it).
  - Nothing changes while the top window has an owner.
- `dlls/winex11.drv/window.c`: `X11DRV_SetDesktopWindow` in the process that made its own X desktop window (the manager)
  always uses and stores that window, not the one stored on the (older) server window; other processes adopt the stored
  one as before.
- `programs/wineboot/wineboot.c`: `--end-session` and `--kill` leave `C:\wex-session-ending` (one name for the prefix:
  its sessions share a wineserver, and a caller such as an elevated broker or a logoff script has no login session
  environment) before they start (removed when the end is refused). The session's supervisor tells a Log Off or shutdown from a crash of the shell by it: the exit status of `wine explorer.exe` is 0
  after a `kill -9` as well. (The first file was `C:\windows\temp\...`: the Windows directory of an account's prefix
  can be shared and read-only, and the file never appeared.)

On a virtual desktop (the X11 session) the other programs' X windows are children of explorer's X desktop window and
go with it: such a program keeps a working desktop handle but cannot create a new X window (the X error ends it).
The Wayland session has no virtual desktop. Suite section `c4_dwm_restart` runs the shell under the session's own
supervisor, kills its explorer, and checks, with a 64-bit and a 32-bit program that ran before the kill, that
`IsWindow`, `FindWindow("Shell_TrayWnd")`, `TaskbarCreated` and a notification icon added again work; that a Low
integrity process is refused during the gap and a service desktop is not adopted; the menu probe with and without
composition; and finally a Log Off as msgina's fallback does it (`wineboot --end-session --force`, and the shell ends
at once), which must end the supervisor with no new shell. Stock Wine has the same code and so, by reading it, the same
failures; that was not run.

## RegFlushKey saves the key's branch (2026-11-25)

Wine `claude/regflush` (one commit on development): `server/registry.c`, `DECL_HANDLER(flush_key)`. For a key that is
not in a managed (e1s) hive, the server saves the branch that holds it (`find_branch_info`, `save_branch`, the path the
periodic and exit saves use) instead of doing nothing. A server that is killed does not run its exit save, so the last
changes were lost; the logon screen's last user (`DefaultUserName`, `logonui.exe` `save_default_user`, which now
flushes) was lost this way in the classic stage. Test: `dlls/advapi32/tests/registry.c` `test_flush_key_saves` (a value
set and flushed is in the prefix's `user.reg`; skipped off Wine).

## Wine's internal locks in \Sessions\N\WineObjects (2026-11-26)

Wine `claude/internal-locks-kernelobjects` (one commit per module on development; the branch name is from the first
draft, which used `\KernelObjects`), from the audit in `docs/SESSION0_CROSS_SERVER.md` ("Audit: Wine's own names in
`\BaseNamedObjects`") and the reviewer's choice of directory. Wine's own internal locks were in the session's
`\BaseNamedObjects` or in `\BaseNamedObjects` itself. Session 0's local namespace is `\BaseNamedObjects`, which M1 will
share with the sessions, so a session could then hold, or create first, a lock that session 0's processes wait on.
They are now in `\Sessions\<the PEB's session>\WineObjects`, which no Win32 name reaches and M1 never forwards; each
keeps the scope it had (the session's; the three absolute names were the server's, the same while a server holds one
user session).

- `server/directory.c`, `create_session`: a permanent `WineObjects` directory in every session, session 0's included
  (NULL descriptor, like its siblings).
- `include/wine/internal_lock.h` (new, LGPL; listed in `include/Makefile.in`): `WINE_INTERNAL_LOCK_DIR_FMT(W)` for code
  that builds the name itself, and `wine_create_internal_mutex` / `wine_create_internal_semaphore` with `CreateMutexW`'s
  and `CreateSemaphoreW`'s results and last errors.
- Names built from the definition: `dlls/kernelbase/security.c` (`WineAppContainerRegistrationLock`, and its tests),
  `dlls/win32u/font.c` (`__WINE_FONT_MUTEX__`), `dlls/win32u/sysparams.c` (`display_device_init`),
  `dlls/winewayland.drv/wayland_zones.c` (`WineWaylandZones`).
- `Create*W` replaced by the helper: `programs/services/services.c` (`__wine_SvcctlInstance`), `dlls/sxs/cache.c`,
  `dlls/fusion/asmcache.c`, `dlls/winspool.drv/info.c`, `dlls/powrprof/powrprof.c`, `dlls/dinput/joystick_hid.c`,
  `programs/winemenubuilder/winemenubuilder.c`, `programs/explorer/desktop.c` (the clipboard and display settings
  restorer mutexes; `src/dlls/wexshell/desktop.c` takes the same objects).
- `dlls/crypt32/rootstore.c`: the root import lock is a mutex (`crypt32_root_mutex`) instead of a semaphore created at
  0, so the waiters wake when the importing process dies instead of waiting forever.
- Test: `dlls/kernel32/tests/sync.c` `test_wine_internal_locks` (services.exe's instance mutex is in
  `\Sessions\<session>\WineObjects`, not under its Win32 name nor `Global\`; skipped off Wine).

## winewayland.drv: no layout request for a scale change alone (2026-11-27)

`dlls/winewayland.drv/wayland_wex.c` (`wayland_wex_update_hosting`), `waylanddrv.h` (`wex_host_client`,
`wex_host_scale`); Wine `claude/wayland-scale-driver-hold`. A hosted native group's layout request (`configure_foreign`)
is not sent when only the output scale changed since the last one (same Win32 client rectangle): the shell converts the
placement first (`wex_scale_changed`, the window keeps its top left and device-independent size) and the request follows
the converted rectangle. Sending it at once, from the unconverted rectangle at the new scale, resized the native client
for the other scale and raced the conversion. Maximized and fullscreen windows keep the driver's own conversion. Test:
`scripts/wexbuild-root/wayland-scale-cycle.sh`, ten runs, hosted foot and the plain window 60 of 60 checks each
(`docs/WAYLAND_DEFAULT.md`, "Hosted case fixed").

## winewayland.drv: a maximized toplevel's zone position is not the window's place (2026-11-28)

`dlls/winewayland.drv/wayland_zones.c` (`item_position`, `wayland_zone_place`); Wine `claude/wayland-scale-driver-hold`
(second commit). The position the compositor reports for a maximized or fullscreen toplevel (the corner) was written
back with `NtUserSetWindowPos`, and the restored rectangle's position was requested for it, so restoring a maximized
window put it at the corner instead of where it was. Both are skipped while the surface is maximized or fullscreen; a
hosted frame (`WEX_WAYLAND_HOST_PROP`) is placed by Win32 in every state and is exempt. Test:
`scripts/wexbuild-root/wayland-placement-cases.sh` (`CASE=max`, plain window: restore at the original place).

## Link-bound tokens: what session 0 believes of a user's server (B132, 2026-11-27)

Wine `claude/link-bound-hardening` (on development), `docs/SESSION0_CROSS_SERVER.md` ("Link-bound tokens"):

- `server/token.c`, `security.h`: `token_map_service_user` (a described SYSTEM, LocalService or NetworkService
  becomes the uid's account SID, the service SID a deny-only group, INTERACTIVE added) and `token_apply_link_policy`
  (BUILTIN aliases but Users and Guests deny-only, unverified and privileged domain groups deny-only, a mapped token's
  SERVICE groups deny-only, a standard user's privileges, at most Medium, elevation Limited or Default, the owner
  reset to the user), unless the account is an administrator and the description is its own.
- `server/session0.c`: `link_policy` in `link_bound_token` (session 0 only, not in development mode), from session
  0's accounts record at every build; a system role without an account record is refused; one log line per uid and
  kind.
- `dlls/wevtsvc/wevtsvc.c`, `include/wine/wex_eventlog.h`: the test operation `WEX_EVTLOG_TOKENVIEW`, answering only
  while the EventLog key has `WexTestOps` = 1.

Test: suite section `s0_hardening` (fails before the change: the system role was SYSTEM in session 0).
- (review) `token_apply_link_policy` keeps of the other NT-authority SIDs only the computed logon groups (a role SID
  claimed as a group is deny-only) and resets a primary group of SYSTEM or Administrators to the account's 513;
  `server/wex_x0lab.c` (lab only): `open ... claim=sy` and `reftoken`, with `token_lab_add_group` (token.c, under
  `WEX_X0_LAB_TEST`) and `x_lab_last_ref_token` (session0_x.c). Lab test in `s0_x0`.
- (follow-up, R9's B0, batch 1150's lab run) `server/token.c`: a mapped token is marked (`session_system`, a flag, no
  SID) and `token_caller_class` gives it `WEX_CALLER_SESSION_SYSTEM` (`include/wine/wex_caller.h`); the accounts
  forward keeps it at the user verdict. `token_apply_link_policy` removes SYSTEM, LocalService and NetworkService
  groups from a description it does not map, instead of making them deny-only. `server/named_pipe.c`: the bridge's
  rule 3 for `wexelevate.r9`, a session's system role only (that class, or in development mode an unmapped SYSTEM),
  refused at open before it takes one of B0's instances, with "session0: pipe open refused ... only a session's
  system role opens this pipe". B0's own descriptor stays `D:P(A;;GA;;;SY)(A;;GRGW;;;AU)`: after the bridge rule
  the server still checks the pipe's descriptor against the agent's token, which is the account with SYSTEM deny-only
  and has, by design, no SID of its own (no ACE may match a session's system role), so a SY-only descriptor refuses it.
  The two gates are both by class, decided by the server: the bridge rule at open, and B0's `r9b_client_ok` at the
  first read; the descriptor keeps anonymous and unauthenticated callers out. A local process of session 0 is not on
  the bridge and could connect through the descriptor; B0 refuses it (class system-local or user).
  Tests: lab `s0_x0` test (e) (a claimed SYSTEM group is absent), lab `r8e2e` (`r9_idle_clients_do_not_hold_broker`:
  a standard user's open is refused at the bridge), `s0_eventlog` and `s0_hardening` (a session's SYSTEM is class 4).
  Rule 3 holds outside development mode only (`session0_dev_mode()`, an accessor in `server/session0.c`): T1 runs
  session 0 with `WEX_SESSION0_DEV=1`, every session as one account, and opens the name from an ordinary program as a
  carrier for the bridge's checks; there, where session 0 maps nothing, the name stays a rule 2 pipe as before B132.
  The fallback for an unmapped SYSTEM is gone: outside development mode every bridged SYSTEM is mapped, so the class
  alone decides. What keeps development mode off an installed system: session 0's server reads `WEX_SESSION0_DEV`
  from its own environment once, at start (`init_listener`); it runs from `wex-session0.service` as `wexsys`, whose
  environment is only what the unit sets (`WINEPREFIX`), and no shipped file names the variable (only the lab and
  suite scripts do). Changing that environment (the unit, a drop-in, `systemctl set-environment`) takes root, and a
  user cannot stand in for session 0 (its socket is in `/run/wineexplorer-session0`, a `wexsys` directory of mode
  0755, and the users' servers check session 0's account at connect). A standard user has no way to set the mode.
  Follow-up, not built (the reviewer, 2026-11-28): defence in depth against a misconfigured install. Session 0 logs
  development mode at start (once, as an error) and refuses it when it runs as the installed unit (as `wexsys`, with
  the machine root `/var/lib/wineexplorer/machine`), so that a stray drop-in cannot quietly switch B132 off.

## winewayland.drv: a maximized window's restore rectangle across a scale change (2026-11-28, B139)

`dlls/winewayland.drv/wayland_surface.c` (`wp_fractional_scale_handle_scale`), `window.c` (`wayland_scale_restore_rect`,
`WM_WAYLAND_SCALE_RESTORE`), `waylanddrv.h`; Wine `claude/wayland-scale-driver-hold` (third commit). The shell converts the
placement of restored windows across an output scale change from explorer (top left kept, client area keeps its
device-independent size), but cannot read the restore rectangle of a maximized window of another process:
`GetWindowPlacement` gives it the current (maximized) rectangle. A window maximized across a scale change then restored to
its old physical size, and shrank or grew again at the next change. When a maximized surface's scale changes, the driver
posts the window a private message and converts `rcNormalPosition` on the window's own thread (`NtUserGetWindowPlacement`,
`NtUserSetWindowPlacement`), by the same rule. Test: `scripts/wexbuild-root/wayland-placement-cases.sh` (`CASE=max`, plain
window, all nine checks), and `wayland-scale-cycle.sh` (three cycles, twice, 12 of 12 each) as the regression.

## win32u, server: GetWindowPlacement on a window of another process (B144, 2026-11-28)

`server/protocol.def` (`window_shm_t`: `normal_rect`, `min_x`, `min_y`, `max_x`, `max_y`, `placement_flags`; the request
`set_window_placement`; the constants `WINDOW_PLACEMENT_VALID`, `WINDOW_PLACEMENT_RESTORE_MAX`), `server/window.c`,
`dlls/win32u/window.c` (`publish_window_placement`, `get_shared_window_placement`, `get_window_placement`),
`dlls/win32u/ntuser_private.h` (`WIN_PLACEMENT_PUSHED`), `dlls/user32/tests/win.c`; Wine
`claude/b144-placement-test` (two commits on development: the test, then the change). What a minimized or maximized window
restores to (`rcNormalPosition`, the minimized and maximized positions, `WPF_RESTORETOMAXIMIZED`) lived only in the owner's
WND, so another process got the current rectangle and dummy values (a `FIXME`); a program that asks about another process's
window (the taskbar's restore, Task Manager) got the maximized rectangle as the place to restore to, and the shell's own
conversion could not read it. The window's shared data now carries it. win32u sends it with `set_window_placement` when the
window changes between normal, minimized and maximized, when `SetWindowPlacement` or the internal normal-placement setter
changes it, and once to clear it when the window is normal again; a window that was never minimized or maximized costs
nothing. For a window of another process `get_window_placement` reads it from the shared data (no server call). A window
created already minimized or maximized has none until its first change, and falls back to the current rectangle as before.
Checked against Windows (a probe running normal, maximize, minimize, restore from a second process: restore rectangle
unchanged at every step, `WPF_RESTORETOMAXIMIZED` after minimize and after restore-to-maximized) and by
`test_other_process_window`, 32-bit and 64-bit. **Known remaining difference (low, not part of this change):** the flags of
a window maximized from the normal state stay `todo_wine`: Windows reports `WPF_RESTORETOMAXIMIZED` for it (checked, also in
the owner), Wine reports 0 (`WIN_RESTORE_MAX` is only set when a minimized window is restored to maximized or when a
maximized window is minimized), in the owner as well as in another process. **Server protocol version: the placeholder 999
(from `make_requests`); the real number is assigned at merge.** The change is general Wine and meant for upstream.

## Mica, Mica Alt and Acrylic: a luminosity then colour blend, not a tint over the blur (2026-11-28)

WineExplorer and wexcomp only (no stock Wine file): `wexhost.h` (`wex_material_default_blend`, `WEX_WINDOW_EFFECT.blend`),
`compose.c` (the X11 composer), `wex-window-v1.xml` (`wex_window_manager_v1` 16, `set_material`), wexcomp
`src/protocols/wex-window.c` and the SceneFX `tex.frag` (`material_blend`). The window's material is the backdrop blurred,
blended with a solid of lightness Y (a luminosity blend, weight L), then with the tint colour (a colour blend, weight a),
fitted to our own Windows 11 measurements (`docs/DWM_MEASUREMENTS.md`, `docs/MATERIAL_BLEND_NOTE.md`,
`scripts/material-blend-model.py`).
**Reference used:** the structure of the blend (a luminosity blend of the blurred backdrop, then a colour blend of the tint,
the luma weights, the clip toward the new luma) follows microsoft-ui-xaml (MIT), commit
7e4b0c2096be402f51cc8f7d203ebf67cff183d0, `controls/dev/Materials/Acrylic/AcrylicBrush.cpp`
(`CombineNoiseWithTintEffect_Luminosity`, `GetLuminosityColor`, `GetTintOpacityModifier`). Structure only: no code is copied
and the constants (Y, L, a per material and mode) are not WinUI's but fitted to our measurements. FerroUI (MIT, a Rust port
of Avalonia) was only the map to that file; nothing of it is used.
Tests: `scripts/wexbuild-root/x11-material-parity.sh` with `CHECK_MODE=blend`, `scripts/glsl-material-blend-test.c` (the
real SceneFX `tex.frag` run offscreen on llvmpipe), `scripts/wexbuild-root/acrylic-bench.sh` (cost), `docs/MATERIAL_BLEND_PLAN.md`.
Vendored SceneFX (wexcomp `subprojects/scenefx`, listed in its `WEXCOMP-NOTES.txt`): `tex.frag` (GLES2 and GLES3) gets the
two blends behind `material_blend`; `fx_render_texture_options`, `wlr_scene_rect` and `fx_pass.c`/`shaders.c` carry the
parameters; the source buffers of `link_tex_program` grow to 4096 and 8192 bytes because the longer shader no longer fits
the upstream 2048 and 4096 (a truncated shader on a real GPU). GPU end-to-end test: `scripts/wexbuild-root/gpu-blend-test.sh`
with `scripts/wex-material-client.c` (24 of 24 states equal the Windows values).
wexcomp's own setting (not vendored code), `wex-window.c`: the scene's shared blur is the plain blur (brightness, contrast and
saturation 1, noise 0) where it had brightness 0.85, saturation 1.25 and noise 0.03 (B151): a blur-behind (Glass) window over a
white wall read 215 (and 225 before the material defaults), it now reads the wall's own 255, as the X11 composer draws it. The
blurred surfaces of the Wayland compositor are therefore up to 15 % lighter than before.
Side effect of the material defaults (wexcomp 9fa2e486, not of the blend): no default tint for Blur, so a plain blur-behind
window lost its 25 % white tint (225 over white before, measured on a GPU, `docs/MATERIAL_BLEND_PLAN.md`, "Glass").

## X3: session 0 waits on and queries a session's processes (2026-11-27)

Wine `claude/x3-process-waits` (on development), M3 of `docs/SESSION0_CROSS_SERVER.md` ("X3 as built"):

- `server/session0_xproc.c` (new, LGPL): the process kind (`WEX_X_KIND_PROCESS`) a user's server serves to session 0
  (open with `link_bound_token`'s token against the process's descriptor; `INFO` for the listed classes) and session
  0's remote process object (its own "Process" type, a descriptor of exactly the granted rights, signaled at the
  death notice or the owner's end), the asynchronous open and the request `x_process_result`.
- `server/session0_x.c`, `session0_x.h`: `WEX_X_INFO` served through the kind's new `info` operation; a held
  reference's `notify` callback (a `NOTICE`, and once when the owner's epoch ends); `x_peer_of_server`.
- `server/session0.c`, `session0.h`: `session0_id_owner` (the live server whose id block holds an id);
  `x_process_init` at start.
- `include/wine/wex_session0.h`: `WEX_SESSION0_VERSION` 9, `WEX_X_INFO`, `WEX_X_KIND_PROCESS`, `struct
  wex_x_info_req`, `struct wex_x_process_info`.
- `server/protocol.def` (`x_process_result`; generated `server_protocol.h`, `request_handlers.h`, `request_trace.h`),
  `server/Makefile.in`.
- `server/process.c`: `open_process` starts the remote open in session 0 (`STATUS_PENDING`, the call in the handle);
  `get_process_info` and `get_process_image_name` answer for a remote process; `get_process_from_handle` gives
  `STATUS_NOT_SUPPORTED` for one; `process_killed` calls `x_process_ended` (the death notice).
- `dlls/ntdll/unix/process.c` (`NtOpenProcess`): on `STATUS_PENDING`, waits on the call and takes the handle with
  `x_process_result`.

Test: suite section `s0_xproc` (`scripts/x3-process-probe.c`, 64-bit and 32-bit openers in session 0).

## X4: session 0 reads a session's process's memory and opens its token (2026-11-27)

Wine `claude/x4-process-read-token` (on `claude/x3-process-waits`), `docs/SESSION0_CROSS_SERVER.md` ("X4 as built"):

- `server/session0_xproc.c`: the process kind's `read` (through `read_process_memory`, `PROCESS_VM_READ` in the
  reference) and `token` (the token's descriptor checked for the caller's token, the description sent); session 0's
  request `x_process_call` (a read or the token on a remote handle, with the open's deadline) and `x_process_result`
  giving the bytes or the token handle (built with `link_bound_token`).
- `server/session0_x.c`, `session0_x.h`: `WEX_X_READ` and `WEX_X_TOKEN` served through the kind's operations;
  `x_peer_uid`.
- `include/wine/wex_session0.h`: `WEX_X_READ`, `WEX_X_TOKEN`, `WEX_X_MAX_READ`, `WEX_PCALL_*`, the request and reply
  structures.
- `server/protocol.def` (`x_process_call`; `x_process_result`'s reply data; generated files).
- `dlls/ntdll/unix/process.c` (`remote_process_read`, `remote_process_token`), `virtual.c` (`NtReadVirtualMemory`),
  `security.c` (`NtOpenProcessTokenEx`), `unix_private.h`: on `STATUS_NOT_SUPPORTED`, the remote call.

Test: suite section `s0_xproc` (`scripts/x3-process-probe.c` mode `readtoken`).

## Codex Win8 compatibility: RPC interface groups, owner rights, pipe client identity, thread I/O priority, service environment (2026-11-28)

Wine `claude/codex-on-1157` (on `claude/x3x4-on-1155`): the nine commits of `codex/win8-rpc-interface-groups`
(`d4c5e3ad`..`7ec4caa0`) and the review's fixes (the services fallback; the interface group's descriptors as Windows
treats them, with the call-time check experimental).
Server protocol 1001.

- RPC interface groups (`dlls/rpcrt4/rpc_server.c`, `rpc_server.h`, `rpc_transport.c`, `rpc_epmap.c`, `rpcrt4.spec`,
  `programs/rpcss/epmp.c`, `include/rpcdce.h`, tests in `dlls/rpcrt4/tests/rpc.c`):
  `RpcServerInterfaceGroupCreateW`, `RpcServerInterfaceGroupActivate`, `RpcServerInterfaceGroupClose` and their types.
  Each group owns its listeners, registrations and endpoint mapper entries; only local `ncalrpc` groups with an infinite
  idle period. The endpoint mapper keeps endpoints that share an interface and object UUID apart, resolves with the
  binding's object UUID, deletes on `RpcEpUnregister` and bounds the towers it returns.
- Owner rights (`server/token.c`, `server/file.c`, test in `dlls/advapi32/tests/security.c`): the implicit grant to an
  unrestricted owner is `READ_CONTROL | WRITE_DAC` (was `STANDARD_RIGHTS_REQUIRED | SYNCHRONIZE`); an effective `OWNER
  RIGHTS` (S-1-3-4) ACE replaces it, an inherit-only one does not. Mode-derived file descriptors grant the owner `DELETE`
  explicitly, so unix-mode files keep it.
- `FSCTL_WINE_PIPE_GET_CLIENT_TOKEN` (new `include/wine/pipe.h`, LGPL; `include/Makefile.in`, `server/named_pipe.c`,
  `dlls/rpcrt4/rpc_transport.c`): the pipe's creating server process gets a `TOKEN_QUERY` identification copy of the local opener's
  token (its thread token if it was impersonating, else its primary). A bridged client, a client below identification
  and a client without a recorded token are refused. `create_pipe_client` records the opener's token when the opener
  impersonates or elevation is enforced; so `query_caller`'s caller class now classifies an impersonating client by
  its thread token in plain and development prefixes too (before: only under enforcement). The token query in rpcrt4
  refuses a connection that is not Wine's named-pipe `ncalrpc` (B3).
- An interface group's descriptors, as measured on Windows (11, build 26300; a server process per group, callers in
  another process at Medium and at Low, unauthenticated and with NTLM packet privacy, interface flags 0,
  `ALLOW_SECURE_ONLY`, `ALLOW_LOCAL_ONLY`, `SEC_NO_CACHE`):

  | descriptor | interface template's | endpoint template's (the pipe's) |
  | --- | --- | --- |
  | `D:(A;;GA;;;WD)`, none, owner = the server's user granted GA | the call reaches the method | connects |
  | granted only to SYSTEM; owner only, empty DACL; READ_CONTROL only; deny Everyone | the call reaches the method | `RPC_S_ACCESS_DENIED` |
  | the interface right (0x1) only | the call reaches the method | connects |
  | `S:(ML;;NW;;;ME)`, a Low caller | the call reaches the method | connects |
  | owner the server does not hold (BA unelevated, SY); a label above the server | activation fails, `ERROR_OUTOFMEMORY` | (not measured) |

  So Windows checks the interface descriptor only at activation, not on calls; the endpoint descriptor is the access
  control (who may connect). Wine now checks the interface descriptor the same way: activation refuses an owner the
  server could not set (its user or a group it may own) and a label above its integrity with `ERROR_OUTOFMEMORY`. The
  endpoint descriptor becomes the ncalrpc pipe's, but **Wine does not check a named pipe's descriptor when a client
  opens it** (stock: `check_object_access` looks at the client end's own descriptor, `obj->sd`, and the pipe's is on the
  named pipe); a plain pipe with `D:(D;;GA;;;WD)` opens under Wine and is refused on Windows. The endpoint refusals are
  `todo_wine` in the test; the fix is a separate change (a known bug), since it changes every pipe open. Codex's call-time check of the interface descriptor (with the review's fixes B1, B2 and the
  inherit-only nit: only the interface right admits a call, labels left to AccessCheck plus an unlabelled-means-Medium
  default) is stricter than Windows and is kept, tested, off, behind `WINE_EXPERIMENTAL=rpcgroupsd` (the owner's
  policy for tested but unneeded code). Turning it on by default as a WineExplorer policy needs a concrete threat and
  the owner's decision. `test_interface_group_security`: the activation cases and every descriptor admitting a call
  (on Windows too), the endpoint descriptor's verdicts, and, Wine only, the experimental check's.
  Codex's write-up said the group authorization "matched native Windows"; for the interface descriptor it did not.
  Its other claims, re-measured on the same host with the branch's own tests: owner rights
  (`test_accesscheck_owner_rights`), `ThreadIoPriority` (`test_thread_io_priority`: normal hint 2, a set through a
  query-only handle denied, round trips, an out-of-range value refused, a 3-byte buffer `STATUS_INFO_LENGTH_MISMATCH`)
  and the endpoint mapper (`test_interface_group_create`: two endpoints of one interface and object UUID, resolution
  after closing one, `EPT_S_NOT_REGISTERED` after both) all pass on Windows.
- `ThreadIoPriority` (class 22) in `NtQueryInformationThread` / `NtSetInformationThread` (`dlls/ntdll/unix/thread.c`,
  `server/thread.c`, `thread.h`, requests `get_thread_io_priority` and `set_thread_io_priority`, test in
  `dlls/ntdll/tests/info.c`): a stored hint with the handle rights Windows checks; high needs
  `SeIncreaseBasePriorityPrivilege`. Host I/O scheduling is not changed.
- Service environment (`programs/services/services.c`): a service started with its account's token gets an environment
  built from that token (its profile), freed after the process is created. Review fix: if the block cannot be built,
  a warning is logged and the service gets the SCM's environment, as before, instead of failing the start.

Review notes (not blocking):

- (a) With the experimental check on, a bridged `ncalrpc` client (a session's program calling a session 0 group server)
  always fails it, since its token is not handed across servers; it would need a `link_bound_token` path.
- (b) `RPCRT4_group_get_client_token` treats the connection as a named pipe; it checks first (B3).
- The experimental check (the FSCTL and AccessCheck) runs on every request; a per-connection cache (as without
  `RPC_IF_SEC_NO_CACHE`) would come with turning it on.
- Wine refuses the interface flag `RPC_IF_ALLOW_SECURE_ONLY` for groups (`RPC_S_CANNOT_SUPPORT`); Windows accepts it.
- (c) The client's requested impersonation level (SQOS) is not recorded, so the identification copy is made whatever the
  client allowed. Identification is the floor, so nothing more can be done with it; the same gap is behind B147.

Open: a restricted token gets no implicit owner rights in either pass of the access check (not a regression: the
restricted pass ANDed the owner grant before too). Windows' rule for a restricted owner was not checked; a black-box
test sometime (failing closed is the safe direction).

Tests: the commits' Wine tests; on WineExplorer T1 and the full normal suite (s0_token, s0_hive, s0_hardening, s0_service,
svc_table, c3).

## WinUI islands over their parent, and a flat backdrop in the extended frame (2026-11-27)

Wine `claude/notepad-bars`, two commits on 864886e6. Windows Notepad (WinUI 3) showed a black tab strip and status bar:
- `dlls/wined3d/swapchain.c` (`dcomp_background_for_window`, `dcomp_capture_background`): a child DirectComposition
  target with `WS_EX_NOREDIRECTIONBITMAP` (a WinUI island) composes over its parent's GDI pixels under it, not over
  zeros (before, every island was opaque black). Glass-sheet popup shapes come from the scene's alpha and are unchanged.
- `dlls/dwmapi/dwmapi_main.c`, `dlls/win32u/dce.c`, `include/wine/dcomp_underlay.h`: a window with a system backdrop
  (`DWMWA_SYSTEMBACKDROP_TYPE` 2/3/4 or `DWMWA_MICA_EFFECT`) and extended margins, where nothing composes alpha (no
  DwmAlpha): dwmapi publishes the backdrop colour and the margins (`__wine_dwm_backdrop*` properties), and the window
  surface flush turns GDI black inside the margins into that colour, as DWM shows the backdrop through GDI's zero alpha.
  Flat without materials: the theme's face colour, 0x202020 in dark mode. With DwmAlpha the compositor draws it.
Test: `scripts/wexbuild-root/island-backdrop.sh` (`scripts/island-backdrop-probe.cpp`: Notepad's sequence without
WinUI), light and dark, 10/10 on Xvfb. The parent underlay applies only where nothing blends alpha (no DwmAlpha on the
top-level). The c4_dwm_popup and c4_dwm_menu checks, run standalone on wexbuild: composition off, both pass before and
after; composition on, identical before and after (that setup lacks the suite's compositor). Not run: the Wayland session (the flush is shared, so it applies there too), the
`c4_dwm_popup`/`c4_dwm_menu` suite sections, Notepad itself.

## dxgi: a DComp scene's surfaces are converted and read back once (2026-11-28)

`dlls/dxgi/swapchain.c` (`dcomp_binding_target_scene`, `dcomp_surface_frame`); Wine `claude/dcomp-activate-no-readback`
(one commit on development). The prepare call translated the layer list and copied every composition surface to a staging
texture; the activate call did it again, although `wined3d_swapchain_set_target_scene` publishes the snapshot saved by
the prepare call and uses the scene of the activate call only as a non-NULL marker. Activation now passes a zeroed scene
(target window, layer count) and converts nothing; a `TRACE(dxgi)` per readback counts them. The cheap argument checks and
the revoke paths are unchanged. Test: `dlls/dcomp/tests/dcomp.c` as it is (1163 tests, 0 failures, 64-bit and 32-bit);
readbacks in that run, counted from the trace: 4 before, 2 after. Review item 3 of `GRAPHICS_ARCHITECTURE_REVIEW.md`; the
UWP agent has no edits in dxgi and confirmed Notepad does not depend on the activate-time conversion.

## B159: a named pipe's descriptor is checked when a client opens it (2026-11-28)

Wine `claude/b159-pipe-sd` (on `claude/codex-on-1157`):

- `server/named_pipe.c` (`named_pipe_open_file`): the requested access is checked against the named pipe's
  descriptor with the pipe's file mapping. Stock Wine stored a pipe's descriptor (`GetSecurityInfo` returns it) but
  never checked it: a client end has no descriptor of its own, and the handle's check (`alloc_handle`,
  `check_object_access` on `obj->sd`) saw none. A pipe without a descriptor opens for everyone, as before. Session 0's
  bridged opens were already checked (bridge accept). Test `test_pipe_descriptor` in `dlls/kernel32/tests/pipe.c`, the
  table measured on Windows 11 (build 26300): a grant only to SYSTEM, an owner with an empty DACL, READ_CONTROL alone,
  FILE_READ_DATA alone and a deny of Everyone refuse `GENERIC_READ | GENERIC_WRITE`; `GENERIC_WRITE` needs
  FILE_APPEND_DATA (FILE_CREATE_PIPE_INSTANCE). Meant for upstream.
- `include/wine/wex_pipe.h` (`wex_pipe_connect`): opens with `GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES`.
  The DWM broker's pipe grants clients other than its user exactly these (0x12018b, `DWM_PIPE_SDDL_FMT`); with
  `GENERIC_WRITE` its SYSTEM and other users' clients would have been refused.
- `dlls/rpcrt4/rpc_transport.c`, `rpc_server.c`: an ncalrpc client opens its pipe with the same rights, and an
  interface group's endpoint descriptor (its own copy) grants them wherever it grants the ALPC connect right (1): on
  Windows an ncalrpc endpoint is a port, and a grant of 1 alone admits a client (measured). The group test's endpoint
  refusals pass.

Inventory before the change (every pipe either tree creates, its descriptor and its clients): only the DWM broker's
clients would have been refused. Every other pipe has no descriptor, or grants its clients what they ask for:
NtControlPipe per service account, eventlog and accounts (WD read/write), wexelevate (AU), wexelevate.r9 (bridged),
the token broker (its user). Not changed here, noted:

- rpcrt4 ignores the `SecurityDescriptor` of `RpcServerUseProtseq*`/`RpcServerUseProtseqEp*` (its pipes get none;
  Windows applies it); for ncacn_np the first instance is created before `protseq` is set.
- Creating a further instance of an existing pipe is not checked for FILE_CREATE_PIPE_INSTANCE; the grants of
  GENERIC_WRITE to WD (eventlog, accounts) and AU (wexelevate, wexelevate.r9) would allow instance squatting once it
  is (they could grant read and write data instead).

## B162: creating a further instance of a named pipe is checked (2026-11-29)

Wine `claude/b162-pipe-instance` (on `claude/b159-pipe-sd`):

- `server/named_pipe.c` (`create_named_pipe`): a further instance of an existing pipe needs FILE_CREATE_PIPE_INSTANCE
  on the pipe's descriptor together with the access asked for, checked before an instance is counted, and the new
  server end's handle gets exactly what the descriptor grants (the end has no descriptor of its own, and a handle
  with WRITE_DAC could rewrite the pipe's). Stock Wine checked nothing, so a client allowed `GENERIC_WRITE` (whose
  FILE_APPEND_DATA is FILE_CREATE_PIPE_INSTANCE) could create its own instance, receive the pipe's clients and
  impersonate them. **WineExplorer deviation:** the process that made the first instance (the pipe keeps a reference
  to it) adds instances unchecked, as before: rpcrt4 makes an instance per ncalrpc connection, and an endpoint's
  descriptor follows an ALPC port's on Windows, where no instance right exists. On Windows that process is checked
  too. It is safe: the creator's first handle has WRITE_DAC, so the exemption grants nothing it could not grant itself. Session 0's bridge checks a bridged client for read, write data and write attributes instead of
  `FILE_GENERIC_WRITE`.
- Our pipes grant their clients `0x12018b` (FILE_GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES) instead of
  `GENERIC_WRITE`: eventlog and accounts (Everyone), wexelevate and wexelevate.r9 (Authenticated Users). Their clients
  open with those rights: netapi32's accounts client, wexelevate's (`src/include/wexelevate.h`, `standard.c`) and the
  suite's probes (accounts, eventlog, system tier, E1).
- Test `test_pipe_descriptor` (kernel32): a child process makes the second instance; refused without the right, and
  with a grant of `0x14` (FILE_APPEND_DATA | FILE_WRITE_EA, which `GENERIC_WRITE` needs) its handle has no WRITE_DAC.

## B147: a pipe server impersonates its client's token, as the client's quality of service asks (2026-11-29)

Wine `claude/b147-pipe-impersonate` (on `claude/b162-pipe-instance`), server protocol 1002 (one bump: the
`sqos` field of `open_file_object`):

- `server/named_pipe.c` (`FSCTL_PIPE_IMPERSONATE`, `create_pipe_client`, `pipe_end_write`, the server disconnect):
  stock Wine gave the server its own token unless elevation was enforced (the FIXME "use the client token"), so a
  low-integrity or restricted client was authorized as the server by every `ImpersonateNamedPipeClient` and
  `RpcImpersonateClient`. Now the opener's token is always recorded and impersonated: with static tracking a copy
  made at the open (`token_snapshot` in `server/token.c`); with dynamic tracking or no quality of service the
  client as it is at the open and at each of its writes (its thread token, else its primary). The level is the lower
  of what the server may have (`token_impersonation_level`) and what the client allowed. The server end keeps the
  client's last token (a bridged client's bound token too), so impersonation works after the client is gone, as on
  Windows, until the server disconnects. The per-message token is its own field (`imp_token`, impersonation only);
  `client_token` stays the identity the client opened with (caller class, `FSCTL_WINE_PIPE_GET_CLIENT_TOKEN`).
- Measured on Windows (11, build 26300): a client impersonating below impersonation level gives no context. With
  dynamic tracking or no quality of service its write fails (`ERROR_BAD_IMPERSONATION_LEVEL`), with static tracking
  the write goes and the server's view stays; Wine does the same, and refuses a pipe open with such a thread token
  (Windows refuses any open with it), so a client cannot present a token it holds at identification level. An
  anonymous client: Windows impersonates a token the server cannot open (`ERROR_CANT_OPEN_ANONYMOUS`). **Deviation:**
  there is no such token in Wine, so `ImpersonateNamedPipeClient` fails (`ERROR_CANNOT_IMPERSONATE`) and the
  withheld identity is never handed over.
- `server/protocol.def` (`open_file_object`: `sqos`, `OPEN_SQOS_*`), `server/fd.c` (`open_file_sqos` while an open
  runs), `dlls/ntdll/unix/file.c` (`server_open_file_object` sends the caller's `SecurityQualityOfService`).
- Tests: kernel32's impersonation rows (static and dynamic tracking, revert) pass and lost their `todo_wine`;
  `test_impersonate_low_client` (a Low client is Low to the server); `test_impersonate_level_rules` (the measured
  rules above, all on Windows too). Left `todo_wine`: EffectiveOnly (two rows) and the anonymous deviation (one).

## B149: connections of a new RPC association bind into one association group (2026-11-29)

Wine `claude/b149-rpc-assoc-group` (on development):

- `dlls/rpcrt4/rpc_assoc.c`, `rpc_assoc.h` (`RpcAssoc_GetClientConnection`, `bind_cs`): a client association learned
  its association group id only when a connection went back to the idle pool. A connection made while the first was
  still in its first call, or several made at once, bound with group 0, and the server put each in a new group.
  Context handles belong to their group, so a handle made on one connection was unknown on another, and a call that
  carried it there faulted with `nca_s_fault_context_mismatch` (`ERROR_INVALID_HANDLE`). Now the group id is recorded
  as soon as a bind is accepted, and while it is unknown connections bind one at a time, so they all join the group
  the first `bind_ack` names; a failed bind records nothing and the next one binds as the first; once the group is
  known nothing waits. A connection counts toward the association before it opens, and the group id is forgotten
  (under the association's lock, re-checked) only when the last connection goes, so a failed connection cannot reset
  the group of connections still using it. WineExplorer met it in the elevation clients: two requests that start the stopped broker
  service at once from one process (one thread's service handle failed while the other's `StartService` held the
  first connection; KNOWN_BUGS B149).
- Test: `rpcrt4:server` `ncalrpc_assoc_group` (a new `hold_call` keeps the first connection busy; `get_handle` makes
  the second; the handle is then used on the first) and `ncalrpc_assoc_group_failed` (a call that fails to bind
  while a handle's connection is busy must leave that handle usable). The suite's `c5_concurrent` tests the cold case again (the B146
  warm-up is gone).

## B158: an inherit-only mandatory label does not label the object itself (2026-11-29)

Wine `claude/b158-inherit-only-label` (on development 1df75250):

- `server/token.c` (`token_access_check`, `check_object_access`): both mandatory-label loops applied every label ACE
  in a SACL, inherit-only ones included, so an object whose label was meant only for its children was labelled too
  (stricter than Windows). Both now skip `INHERIT_ONLY_ACE`, as the DACL pass already did. Found in review of the RPC
  interface group check (KNOWN_BUGS B158).
- Test: `advapi32:security` `test_accesscheck_inherit_only_label` (a Low token against `FILE_ALL_ACCESS` for
  Everyone: an inherit-only High label beside the object's own Low label leaves write; a plain High label takes it).
  The rows follow Windows measurements; two older differences stay `todo_wine`: an unlabelled object counts as Medium
  no-write-up on Windows, and Wine's no-write-up leaves `FILE_DELETE_CHILD`.

## B167, B166: an RPC endpoint's pipes get its descriptor; ncalrpc labels as on Windows (2026-11-29)

Wine `claude/b167-endpoint-sd` (on batch 1162's cc5447a1, which has B149):

- `dlls/rpcrt4/rpc_server.c` (`make_endpoint_sd`, `endpoint_sd_to_pipe`, `RPCRT4_use_protseq`), `rpc_transport.c`,
  `rpc_binding.h`, `rpc_server.h` (`open_endpoint` takes the descriptor; `RpcConnection.listen_sd`): the
  SecurityDescriptor of `RpcServerUseProtseq`, `RpcServerUseProtseqEp` and their Ex forms was ignored and every
  endpoint's pipe had no descriptor, so anyone could open it and add instances to it (FILE_APPEND_DATA is
  FILE_CREATE_PIPE_INSTANCE) and receive its clients (B167). Each endpoint's listener now keeps its own copy, freed with
  the listener, and gives it to every instance it creates:
  - ncacn_np: the caller's descriptor as given; without one, the one Windows' runtime gives (measured on Windows 11):
    Everyone and Anonymous `0x12019b` (read and write without FILE_APPEND_DATA), the creator full access.
  - ncalrpc (an ALPC port on Windows): the caller's descriptor with the port's connect right, and GENERIC_READ,
    GENERIC_WRITE and GENERIC_ALL, mapped to the pipe rights a client opens with (measured: GENERIC_READ alone
    connects, READ_CONTROL alone does not); without one, the ncacn_np default (any caller connects on Windows). A
    no-write-up mandatory label is dropped (B166, measured: a Low process connects to an endpoint labelled Medium
    no-write-up, by `RpcServerUseProtseqEp` and by an interface group).
  - ncacn_ip_tcp: no descriptor. An endpoint already in use keeps its descriptor; interface group endpoints use the same
    helper.
  - The ncacn_np client opens with read, write data and write attributes (`0x12018b`, as the ncalrpc client does), not
    `GENERIC_WRITE`, which the default descriptor does not grant to others.
- **The review's R1:** an ALPC port has no instances, but a port's GENERIC_ALL or GENERIC_WRITE on Wine's pipe held
  FILE_CREATE_PIPE_INSTANCE, and GENERIC_ALL also WRITE_DAC and WRITE_OWNER: "Everyone: all" would have let any process
  add its own instance, take the next client and impersonate it, or rewrite the descriptor. For ncalrpc, an allow
  ACE's generic rights are mapped to file rights and lose those three, except the creator's (its SID, or OWNER RIGHTS);
  deny ACEs are kept. **Deviation:** another process cannot change an ncalrpc endpoint's descriptor even when it
  grants that. (ncacn_np keeps its descriptor as given: there it is Windows' own semantics.)
- **Who becomes reachable (the review's R2):** session 0's bridge forwards svcctl, eventlog, accounts and
  wexelevate.r9 (listed) and every other static ncalrpc name a session's server does not have itself (B17: as on
  Windows, where `\RPC Control` is one directory for the machine). Not bridged since B17: rpcss's epmapper, irot and
  irpcss, lsass's lsasspirpc, and names made from a process id or OXID (`LRPC<pid>.<n>`, COM's `OLE_<oxid>`).
  Unlisted ncacn_np endpoints (plugplay, atsvc and epmapper over np) are not bridged either. So of Wine's own
  endpoints, schedsvc's atsvc and msi's custom action servers (`msi<pid>`) are reachable from a session whose own
  instance is missing. Before B167 these pipes had no descriptor (the bridge admitted everyone with every right);
  after it, Everyone 0x12019b still admits everyone, without instances or WRITE_DAC. **No reach widened; rights
  narrowed.** Neither of those two checks its callers per call; closing that is its own change (same batch).
- **Deviation (B162's):** Windows refuses an ncacn_np endpoint whose descriptor does not let the server itself add
  instances (`RPC_S_DUPLICATE_ENDPOINT`, 1740, measured); Wine lets a pipe's creator add instances (`todo_wine`).
- Tests (`rpcrt4:server`): the server registers ncalrpc endpoints that deny Everyone, grant Everyone GENERIC_READ, and
  carry a Medium no-write-up label, one granting Everyone all (OWNER RIGHTS read, so the same user gets no implicit
  WRITE_DAC: another process may neither add an instance nor open it for WRITE_DAC, Wine only), and ncacn_np
  endpoints with GENERIC_READ | GENERIC_WRITE, GENERIC_READ only and no
  descriptor; a client process is refused (5) by the first and connects to the others, a Low client process connects
  to the labelled one, and the ncacn_np pipes' DACLs read back as measured (Windows' mapping of the ACEs' generic
  rights at creation is `todo_wine`: Wine keeps them, access checks map them). Without the change the deny endpoint
  admits the caller and the default pipe has no DACL (2 failures); without B166's part the Low caller is refused.
  On a non-elevated Windows host the test skips its server part (firewall), so the Windows evidence is the black-box
  probe of the same cases.

## B173: session 0's bridge never forwards a per-session service's endpoint; msi's custom action endpoint is its own (2026-11-29)

Wine `claude/bridge-session-services` (on `claude/b167-endpoint-sd`):

- `include/wine/wex_caller.h` (`WEX_SERVICE_TOKEN_PER_SESSION`, the marker S-1-87-1), `programs/services/services.c`
  (`get_service_token`), `server/token.c` (`create_service_token`, `token_add_session_service_group`,
  `token_is_session_service`), `server/named_pipe.c` (`pipe_bridge_find`): session 0's bridge forwards any static
  ncalrpc name a session's server lacks (B17: Windows' `\RPC Control` is one directory for the machine). A per-session
  service (default_session_service, WexSessionService) has no business being reached across sessions: Wine's (the
  Task Scheduler, MSIServer, ...) check no callers, and on Windows they are one service. When a session lacked its own
  instance, a standard user's `\pipe\lrpc\atsvc` reached session 0's Task Scheduler. services.exe, the one place
  that decides which services run per session, starts their processes with `WEX_SERVICE_TOKEN_PER_SESSION` on
  `create_service_token`, and the server gives that token the marker group S-1-87-1 (a Wine-private authority, 87; no
  Windows SID uses it and no ACE names it; only `create_service_token`, which only the system role may call, adds it).
  The bridge then answers an ncalrpc endpoint whose pipe creator carries it as not found. The listed pipes (svcctl,
  eventlog, accounts, wexelevate.r9) are session 0's by design and stay bridged; so do third-party session-0-only
  services' endpoints, as on Windows. **Deviation:** the group shows in those processes' token groups.
- `dlls/msi/custom.c` (`custom_endpoint_sd`): the custom action endpoint (`msi<pid>`) gets
  `O:<user>D:(A;;GA;;;<user>)(A;;GA;;;SY)`. The custom action hosts the install starts run as its user
  (`get_admin_token`), so they connect; another account, a session's user bridged to an install in session 0
  included, does not (B167 makes ncalrpc descriptors effective; the creator's ACE keeps its rights).
- Tests: suite section `s0_bridge` (two demand-start test services in session 0 whose processes make `lrpc\<name>`:
  the per-session one's token has the marker and the standard user's session gets not found for its endpoint; session
  0's own one is reached), `c7_msi` (a per-machine install's deferred custom action still runs, elevated), T1's
  `lrpc_*` (B17's static names still bridged).

## Delegated input: a click on a WinUI island goes to the Windows App SDK's input thread (2026-11-29)

Wine `claude/delegated-input`; design `docs/uwp/DESIGN_DELEGATED_INPUT.md` (measured on Windows 11 at the interface
boundary, signed off with conditions by the orchestrator and the Session 0 reviewer):

- **On by default since batch 1171 (owner's decision, 2026-11-30; Wine `claude/delegated-input-default`).** Until
  then it was behind `WINE_EXPERIMENTAL=delegatedinput`, because Notepad's UI thread fail-fasted after a delegated
  press (B175, fixed in batch 1168: msctf's `TF_Notify`). The deviations below (B172, B225, B226) are accepted until
  phase 2. While no sink has a delegate (any program that is not a Windows App SDK app), the mouse path reads one
  counter per message and does nothing else; `GetPointerInputTransform` gives `ERROR_NO_DATA` for a pointer without a
  transform, as documented.
- `dlls/user32/input.c`, `user32.spec`: `DelegateInput` (ordinal 2503) takes its seven arguments (stock: six, a stub)
  and goes to win32u through `NtUserCallHwndParam_DelegateInput` (`include/ntuser.h`, `struct delegate_input_params`).
  The first argument is the source thread id (0: the caller), the fourth the delegate window, the seventh the sink;
  the checks and error codes are Windows' (`tests/uwp/alpc/delegateinput-probe.c`). The routing goes by the sink, not
  by that thread (Notepad names a thread of its own there).
- `dlls/win32u/input.c`: a composition input sink remembers its delegate, source thread and the island window's
  screen origin; a process-wide count of delegated sinks keeps every lookup off the mouse path while it is 0; a
  destroyed delegate is forgotten. The delegate thread's pointer gets `POINTER_FLAG_HASTRANSFORM` and the pressed
  buttons in `dwKeyStates` (measured).
- `NtUserGetPointerInputTransform` (stock: a stub syscall; `win32u.spec`, `win32syscalls.h`, `main.c`, a WoW64 thunk in
  `dlls/wow64win/user.c`, `include/ntuser.h`), behind user32's `GetPointerInputTransform` (stock: not exported): for
  delegated input the identity translated by the island window's screen position, as measured; otherwise
  `ERROR_NO_DATA`, as documented.
- `dlls/dcomp/device.c`: visual private method 35 stores the sink on the visual (stock: dropped); at Commit a window
  target whose committed tree (portal snapshots included) holds a sink publishes it as the window property
  `__wine_dcomp_input_sink` (`include/wine/dcomp_underlay.h`), outside the device lock, own-process windows only.
- `dlls/win32u/message.c` (`process_mouse_message`): button downs, ups and moves (hover too), for a window of the
  process that carries the property (or the island's own `InputSiteWindowClass` child of the same thread; a plain
  child of any thread keeps its input), are posted to the delegate as `WM_POINTERDOWN`/`UP`/`UPDATE`
  (pointer 1, primary) and accepted, even on a peek; leaving an island posts `WM_POINTERLEAVE`; the wheel is not
  diverted (all measured). The delegate's thread updates its pointer state when it retrieves the message, so its
  `GetPointerInfo` works. The mouse-to-pointer switch is one helper shared with mouse in pointer. X buttons are
  diverted but were not measured.
- **Deviations (accepted, KNOWN_BUGS):** no capture (capture is observable), so an up released over another thread's
  window or the desktop is not diverted (B225), and leaving the island for such a window posts no leave (B226; Windows
  does both, measured); the pointer message reaches the input thread only after the UI thread has retrieved the mouse
  message (input waits for a busy UI thread, and can overtake queued keys): B172. All three have that one cause;
  phase 2 routes the input in the server. `tests/uwp/alpc/delegated-stress-probe.c` forces each of them. Until then, a later press with no other
  button held (or a move with none held) drops a delegate whose up went elsewhere. A window that shows several sinks
  (several portals) publishes the first, with a FIXME: Windows hit-tests the visuals.
- Tests: `dlls/user32/tests/input.c` `test_delegated_input` (the argument checks also pass on Windows; the routing,
  one pointer message per click with a peek first, `GetPointerInfo` and `GetPointerInputTransform` on the delegate's
  thread, the island gets nothing, a plain child of another thread keeps its clicks, and the island gets the click
  back without the property). 64-bit only: the 32-bit sink block layout is not known.

## X5: global sections across Wine servers (2026-11-29)

Wine `claude/x5-sections-1163` (on development `5e66a811`), `docs/SESSION0_CROSS_SERVER.md` ("X5"), the reviewer's
conditions C1-C5. Server protocol 1004.

- `include/wine/wex_session0.h`: `WEX_SESSION0_VERSION` 10; `WEX_X_KIND_GLOBAL`, `WEX_X_TYPE_SECTION`,
  `WEX_X_GLOBAL_OPEN` and `WEX_X_GLOBAL_CREATE`, `struct wex_x_global_open`, `struct wex_x_section_info`.
- `server/session0_x.c`, `session0_x.h`, `session0.c`: X frames may carry one descriptor (SCM_RIGHTS), accepted only
  on the reply to a pending `x_call_fd` (C4; any other frame with a descriptor is malformed); a kind's `reply`
  operation and the OPEN cache's `created`, so a replayed OPEN reply regenerates its descriptor.
- `server/session0_xsection.c` (new, GPL): the global kind. Session 0 owns every `Global\` section: an anonymous one is
  backed by a sealed memfd (mode 0600, `F_SEAL_GROW|SHRINK|SEAL`, `MFD_NOEXEC_SEAL`); a session's creation needs
  `SeCreateGlobalPrivilege` (C2), never `SECTION_MAP_EXECUTE` or an executable protection (C5), the creator's
  descriptor passes `sd_check_new_object` (C3), and each creating uid is capped at 256 sections and 1 GiB. The
  holder (the session's server) builds a local section over the received descriptor (read-only reopen for a
  read-only grant), checks its size and seals, and names it `\BaseNamedObjects\NAME`. New request
  `x_object_result` (C1, keyed by type) gives ntdll the handle when the call completes.
- `server/mapping.c`, `file.h`, `directory.c`, `object.h`: global sections (`create_global_backing`,
  `x_create_global_section`, `x_open_global_section`, `x_create_remote_section`), their charge, `global_bno_name`;
  `create_mapping`/`open_mapping` in a session route `Global\` names to session 0. A file-backed `Global\` creation in
  a session stays local (FIXME) and needs `SeCreateGlobalPrivilege`. `SEC_RESERVE` on a global section commits it
  whole on both sides (deviation, `KNOWN_BUGS`). Without sealed memfds at run time, session 0's own anonymous
  `Global\` sections fall back to stock's temporary file (not shareable, a FIXME once). Cacheability flags
  (`SEC_NOCACHE`, `SEC_WRITECOMBINE`) on a session's global creation are dropped (FIXME once).
- `server/token.c`, `security.h`: `sd_check_new_object` (Windows' rules for a new object's descriptor: the owner,
  a label above the creator's integrity, an audit ACE). Only X5 uses it; local creations do not yet (`KNOWN_BUGS`).
- `server/protocol.def` (`x_object_result`; generated files), `server/Makefile.in`.
- `dlls/ntdll/unix/sync.c`: `NtCreateSection`/`NtOpenSection` wait for the call on `STATUS_PENDING`
  (`global_object_result`); an anonymous executable protection asks for `FILE_EXECUTE`. The stock server ignores
  `file_access` for an anonymous mapping (it is read only for a file's), so a local section is unchanged; a
  session's server reads it for the protection it sends session 0 (which refuses it, C5).

Test: suite section `s0_xsection` (`scripts/x5-section-probe.c`): both ways at 64 and 32 bits, exists, name,
read-only, denied, mismatch, the standard user's refusals, `SEC_RESERVE`, the backing's mode and seals, the
executable refusal, the owner and label refusals, the creator's cap, `Local\` per session, a user's view outliving a
restart of session 0, an elevated administrator's section opened by session 0. C4 (a descriptor on any other frame
is refused, both ways): `s0_x0` (lab `frame ... fd`).

## Event Log and the systemd journal, J1 (2026-11-27)

Wine `claude/eventlog-journal-j1-1163` (on development 5e66a811), `docs/EVENTLOG_JOURNAL.md` ("J1 as built"):

- `dlls/wevtsvc/journal.c` (new): session 0's EventLog service keeps the connection to `wex-journal-bridge`, stores the
  mapped journal events it receives (parsed as untrusted: caps, terminated strings, control characters and escapes
  stripped) with their cursor in the record's data, and sends back the records it stores otherwise.
- `dlls/wevtsvc/unixlib.c`, `unixlib.h` (new), `Makefile.in` (`UNIXLIB = wevtsvc.so`, the module's first Unix
  library): the socket to the bridge's fixed path (Wine's Winsock has no `AF_UNIX`), `SOCK_STREAM | SOCK_CLOEXEC`,
  `MSG_NOSIGNAL` on every send, a deadline on connect, send and receive; `connect_to` has `wexjoin`'s shape
  (`src/dlls/wexjoin/unixlib.c`); the 32-bit side's `__wine_unix_call_wow64_funcs` (the parameters have one layout).
- `dlls/wevtsvc/wevtsvc_msg.mc` (new): the message module of the service's and the bridge's sources, our own wording.
- `dlls/wevtsvc/wevtsvc.c`, `wevtsvc_private.h`: `evt_build_record` exported within the module; reported records and
  the service's own go to the bridge (`journal_record`); the completion key `JOURNAL_KEY` dispatches the bridge's
  events; `journal_start` and `journal_stop` in session 0.
- `include/wine/wex_journal.h` (new, listed in `include/Makefile.in`): the wire format, shared with the bridge.
- `loader/wine.inf.in`: the `Linux` log (`CustomSD`: SYSTEM full, administrators read and clear), and the sources
  Service Control Manager, Disk, EventLog and Linux Kernel with the message module.

## B179: a named pipe client open by Windows' rules (2026-11-29)

Wine `claude/b179-pipe-client-access` 0c60fd27 (on batch 1164's a8585085), measured on the Windows host (build 26300;
the table in docs/B164_BRIDGED_PIPE_ACCESS.md, branch claude/b164-design):

- `server/named_pipe.c` (`pipe_client_check`, used by `named_pipe_open_file`) and `server/token.c`
  (`check_object_access` for a local client end, whose descriptor is its pipe's, B159): a client open is checked with
  the request mapped by the pipe type's file mapping **without** `FILE_CREATE_PIPE_INSTANCE` (`FILE_APPEND_DATA`, which
  `GENERIC_WRITE` brings; Windows never checks it on a client open, yet grants it) and **with**
  `SYNCHRONIZE | FILE_READ_ATTRIBUTES` (checked and granted on every client open; without them nothing opens, the
  owner's implicit rights and `MAXIMUM_ALLOWED` included). Before, since B159, a `GENERIC_WRITE` client of a pipe
  granting Everyone `0x12019b` (rpcrt4's endpoint default) was refused. The instance bit gives no authority: a pipe end
  has no Unix fd, so `NtWriteFile`'s `FILE_APPEND_DATA` fallback ends in the server's write request, which needs
  `FILE_WRITE_DATA`. The rule lives in one function, `pipe_client_request` (named_pipe.c), used by both places.
- `DuplicateHandle` with a new access on a client end: within the source handle's access Wine gives exactly what is
  asked without a check, as Windows does (measured: a `GENERIC_READ|GENERIC_WRITE` client duplicated to
  `FILE_READ_DATA` gets 0x1, to `GENERIC_READ` 0x120089, to `SYNCHRONIZE` 0x100000); beyond it, `check_object_access`
  re-checks by the client rule, so the duplicate also gets `SYNCHRONIZE | FILE_READ_ATTRIBUTES` when the descriptor
  allows them (harmless, every Windows client grant carries them).
- Tests: kernel32:pipe `test_pipe_client_access` (the measured rows, granted access by `NtQueryObject`, and a handle
  with only `FILE_CREATE_PIPE_INSTANCE` cannot write, read or set the pipe's state). Both architectures pass apart from
  B170's known lines.

## B164: a bridged pipe open checked with the client's own access (2026-11-29)

Wine `claude/b164-bridged-access-1165` (on batch 1165's Wine), docs/B164_BRIDGED_PIPE_ACCESS.md
(signed off with the reviewer's conditions). Session link version 11 (10 is X5's).

- `include/wine/wex_session0.h`, `server/session0.c`, `session0.h`: the PIPE request carries the opener's access after
  its process id; the reply's value is what session 0 granted.
- `server/named_pipe.c`, session 0 (`pipe_bridge_accept`): the fixed mask (read, write data, write attributes) goes;
  the client's request is checked by `pipe_client_check` (B179's rules: the instance bit not checked, `SYNCHRONIZE |
  FILE_READ_ATTRIBUTES` always) with the link-bound token, and the sharing by the generic rights asked, as a local
  open.
- `server/named_pipe.c`, the session's server (`pipe_bridge_open_remote`): the grant is intersected with the request
  (unless `MAXIMUM_ALLOWED`), and the bridged client end gets **its own descriptor** (owner SYSTEM; the grant for
  everyone and for OWNER RIGHTS), which `pipe_end_get_sd` and `pipe_client_sd` return, so the handle never holds more
  than session 0 granted. Before, every end shared the proxy pipe's descriptor.
- Deviations: `WRITE_DAC`, `WRITE_OWNER` and `ACCESS_SYSTEM_SECURITY` on a bridged end could only change the proxy,
  never session 0's pipe: refused when asked by name (a FIXME once), dropped from `MAXIMUM_ALLOWED` (on Windows the
  pipe's creator gets `WRITE_DAC` that way), and `SetSecurityInfo` on the end gives 5. So `GENERIC_ALL`, which maps to
  both, is refused on any bridged open, even where Windows would grant it (a GA ACE for the caller; no audited client
  asks for it). `NtQuerySecurityObject` on a bridged end shows its own descriptor (Windows shows the server pipe's).
- Tests: suite section `s0_bridge` (`scripts/b164-pipe-probe.c`): the measured "other account" grants through the
  bridge, a read-only and an outbound pipe, the proxy end's rows, a `FILE_CREATE_PIPE_INSTANCE` handle's lack of
  authority, a 32-bit client.

## B183: one proxy descriptor for a holder's objects across Wine servers (2026-11-29)

Wine `claude/b183-proxy-sd-1165` (on B164, on batch 1165's Wine), KNOWN_BUGS B183 (the B164 review):

- `server/token.c`, `security.h`: `make_proxy_sd( granted )` (owner and group SYSTEM; the grant for Everyone and for
  OWNER RIGHTS, which takes the owner's implicit `READ_CONTROL | WRITE_DAC` away: a session's system role is SYSTEM in
  its own server) and `proxy_set_sd` (a holder's object refuses a new descriptor with 5: its descriptor only says what
  session 0 or the session granted, and a change would change nothing there).
- Users: B164's bridged pipe end (named_pipe.c), X3's remote process (session0_xproc.c, `.set_sd = proxy_set_sd`) and
  X5's holder section (session0_xsection.c; `mapping_set_sd` in mapping.c refuses for a holder's section). Before,
  X3's and X5's descriptors had no OWNER RIGHTS entry, so their SYSTEM owner got the implicit `WRITE_DAC`.
- X3's and X5's holders also drop `WRITE_DAC`, `WRITE_OWNER` and `ACCESS_SYSTEM_SECURITY` from the grant they
  keep, as B164's end does, but **dropped, not refused**: `PROCESS_ALL_ACCESS` and `FILE_MAP_ALL_ACCESS` are everyday
  requests, and these holders make the handle from the grant without an access check (`x_object_result`,
  `alloc_handle_no_access_check`), so the open succeeds without the three rights and a later `SetSecurityInfo` gets 5.
  B164's end refuses an explicit request instead: there `alloc_handle` checks the request against the end's
  descriptor, so a refusal is the only coherent outcome (and no audited pipe client asks for them).
- Tests: `s0_xproc` `st_session0_process_proxy_has_no_owner_write_dac` (session 0's SYSTEM program: DuplicateHandle to
  `WRITE_DAC` 5, 2 entries, `MAXIMUM_ALLOWED` without it); `s0_xsection`
  `x5_holders_section_is_a_proxy_without_write_dac` (a section granting GA: no `WRITE_DAC`/`WRITE_OWNER`,
  DuplicateHandle 5, 2 entries); B164's `s0_bridge` rows.

## B165: a named pipe made without a descriptor gets Windows' default (2026-11-29)

Wine `claude/b165-pipe-default` (on B183), docs/B165_PIPE_DEFAULT_DACL.md (branch claude/b165-design; measured on
Windows 11 and 10 for Medium, Low, elevated and SYSTEM tokens), a behaviour change for every Wine program:

- `server/token.c`, `security.h`: `make_pipe_default_sd( token )`: owner the token's owner, group its primary group;
  `FILE_ALL_ACCESS` for SYSTEM, Administrators and the token's owner (the creator: Administrators twice under an
  elevated token, as Windows writes it), `FILE_GENERIC_READ` for Everyone and anonymous; below Medium the token's
  label (no write up). `server/named_pipe.c`: a pipe whose first instance comes without a descriptor gets it, from
  the effective token (an impersonating creator's client is the creator). An explicit descriptor, a NULL DACL
  included, is kept. Before, such a pipe had no descriptor and opened to everyone with any access.
- `dlls/kernelbase/sync.c` (`CreatePipe`): an anonymous pipe without a descriptor gets the token's default DACL,
  copied as it is (Windows gives unnamed objects that; Wine's anonymous pipes are named, so the server would give the
  named default). Every caller gets it: msvcrt `_pipe`, cmd, wshom.ocx, appxdeploymentclient.
- Nothing changes through the session 0 bridge: a session reaches only explicit descriptors (rpcrt4's endpoints,
  B167; the listed pipes, B164's audit).
- The effect on programs: one that makes a pipe with a NULL descriptor and expects another account to write to it
  now gets read-only access for that account, as on Windows (the suite's stand-in ncalrpc endpoint in
  sysrun_roles_probe did, and now has rpcrt4's descriptor). Wine programs that relied on open-to-all pipes break the
  way they would on Windows.
- Tests: kernel32:pipe `test_pipe_default_descriptor` (the five entries and the owner; the Low creator's label; the
  anonymous pipe's DACL equal to the token's default DACL; an explicit NULL DACL open to another account; the
  anonymous token's read and refused write, skipped while Wine has no `ImpersonateAnonymousToken`). advapi32:security
  `test_named_pipe_security`'s default descriptor rows pass and are no longer `todo_wine` for the pipe (they stay so
  for mutexes, events and semaphores, `default_sd_todo`).

## B169: a swapchain release no longer waits for dxgi's repaint sink to close (2026-11-30)

Wine `claude/b169-dcomp-close`:

- `dlls/dxgi/factory.c` (`dcomp_destroy_window`): the repaint sink of a composition swapchain (the message-only window
  on dxgi's `wine_dxgi_dcomp` thread, see above) was closed with `SendMessageW(WM_CLOSE)` from the releasing thread.
  While a thread waits in `SendMessage` it handles the messages other threads send to it. Notepad's UI thread released
  a swapchain while it tore its menu flyouts down, and the `WM_SETCURSOR` its text box forwarded to the main window
  (as `DefWindowProc` does, on Windows too) re-entered the Windows App SDK's input code in the middle of the teardown,
  which fail-fasts (`Microsoft.UI.Input`, c0000602; B169). On Windows no window of another thread takes part in a
  swapchain release. The close is now posted, and the release does not wait. Nothing needs the window gone first: the
  release already removed the swapchain property and the target's sink entry, so a repaint that reaches the window
  before the close finds no swapchain. The window is message-only (`HWND_MESSAGE`, no owner, style 0), so its destroy
  sends nothing to other threads.
- Lab (shipped batch 1163, Alt+F/E/V after typing, ten runs): B169 in 0 of 10, against 3 of 5 without the change and
  2 of 4 in light-trace runs; all three menus opened and painted in 10 of 10 (2 of 5 before). B168 (2 of 10) is
  separate. No deterministic test: the crash needs a sent message to arrive during the release. dxgi_test and
  dcomp_test, 64-bit and 32-bit, give the same results with and without the change (dxgi: the same 67 failures of the
  lab's virtual display, refresh rate and window size, in both; dcomp: 0).

## winex11: VkKeyScanEx answers as Windows' layout tables do (2026-11-30)

Wine `claude/vkkeyscan-us`:

- `dlls/winex11.drv/keyboard.c` (`X11DRV_VkKeyScanEx`, new `find_keysym_key`): compared with Windows 11 on the US
  layout for every character 0 to 0x2ff (`tests/uwp/alpc/vkscan-probe.c`), Wine differed for 20 characters. '(' and
  ')' had no key: `XKeysymToKeycode`'s first key for them is evdev's keypad parenthesis, which has no virtual key.
  '<' gave the pc105 extra key (`VK_OEM_102`, where Windows gives Shift+`VK_OEM_COMMA`). Control characters went
  through X special keysyms (0x14 Scroll Lock, 0x03 Ctrl+C; 0x00, 0x1c to 0x1f and 0x7f no key), where Windows gives
  Ctrl combinations of its layout (0x03 `VK_CANCEL`, 0x0a Ctrl+Return, 0x13 Ctrl+S, 0x00 Ctrl+Shift+2, 0x7f
  Ctrl+Backspace).
- Control characters (below 0x20 and 0x7f) are now answered by win32u's layout tables (the driver returns -256; the US
  table has Windows' Ctrl columns). winex11 has no per-layout tables, so with another X layout the control characters
  follow the US Ctrl combinations: Ctrl+letter is positional by virtual key and right on every layout, but the
  punctuation rows (Ctrl+`VK_OEM_5`, Ctrl+Shift+2, 6 and minus) can differ from that layout's Windows. For the others every
  key that has the keysym is considered: one with a virtual key on the lowest shift level, the pc105 extra key only
  when no other key has it.
- The Windows App SDK asks `VkKeyScanExW` for 224 characters when Notepad opens its Edit menu.
- Test: `dlls/user32/tests/input.c` `test_VkKeyScanEx_us`, the measured values; it skips (and checks nothing) unless the
  thread's layout is US (0x04090409). Run user32:input alone on its display: a shared X display gave keyboard-hook
  noise. Lab: the probe
  matches Windows for all 768 characters; user32:input passes on 64-bit and 32-bit.

## B169 (continued): dxgi creates the repaint sink without handling sent messages (2026-11-30)

Wine `claude/b169-dcomp-create` 9ca1b000, on `claude/b169-dcomp-close`:

- `dlls/dxgi/factory.c` `dcomp_create_repaint_sink`: `SendMessageTimeoutW(SMTO_BLOCK, 5 s)` instead of
  `SendMessageW`. Messages that other threads send to the creating thread no longer run inside
  `CreateSwapChainForComposition`. The helper only creates a message-only window and sends nothing back, so blocking
  cannot deadlock.
- On a timeout the composition window receives its own repaints. A sink that the helper creates later stays unused,
  which leaks one message-only window.
- Lab, on 1163 with both B169 changes: B169 in 0 of 6 Notepad runs, all menus in 6 of 6; dxgi and dcomp tests as
  shipped, 64/32-bit.

## B184: win32u composition input sinks start zeroed; a reused handle value finds its live sink (2026-11-30)

Wine `claude/input-sink-init` 3fed59da, `dlls/win32u/input.c`, a fix to the delegated input code above:

- `NtCreateCompositionInputSink` allocates the entry with `calloc`. With `malloc`, `delegate`, `source` and `origin`
  held stale heap contents. Closing such a sink decremented the delegated-sink count without a matching increment,
  even with the flag off, and a lookup could return a stale delegate.
- A failed `NtAllocateLocallyUniqueId` no longer leaks the kept handle.
- `find_composition_input_sink` drops every stale entry of a handle value and goes on searching. A sink closed with
  `NtClose` leaves its handle value to the next sink, whose entry sits behind the stale one.
- A pointer updated by input that is not delegated no longer keeps an island's transform.
- user32:input: 0 failures on 64-bit and 32-bit with the flag off. Run it once per wineserver; a second run in the same
  server fails its key-state checks with or without this change (B194).

## B168: wined3d moves GL contexts off a destroyed swapchain (2026-11-30)

Wine `claude/b168-context-swapchain` 8884c6cd, `dlls/wined3d/adapter_gl.c`:

- The problem: a GL context belongs to the device and a thread, and points at the swapchain it last drew to
  (`wined3d_context_gl_activate` re-points it only for a swapchain's texture). Drawing to a texture of no swapchain
  (offscreen, or a DirectComposition surface) keeps the pointer. Nothing changed it when that swapchain was freed, so
  the next acquire took the window and the device context from freed memory. That is "wglSetPixelFormatWINE failed
  ... device context 0" when the memory was zeroed, and a page fault otherwise. Notepad frees a flyout's swap chain
  whenever a menu closes.
- The fix: `adapter_gl_destroy_swapchain` frees the swapchain through `wined3d_cs_destroy_object`, after the work
  queued before it (the buffers' destruction included). On the CS thread, contexts that point at it move to
  `device->swapchains[0]`.
- Why no live context is left pointing at NULL: a context exists only after `wined3d_device_init_3d`, which sets
  `swapchains[0]`. When the dying swapchain is `swapchains[0]` itself, `wined3d_swapchain_decref` first calls
  `wined3d_device_uninit_3d`. That queues `wined3d_device_gl_delete_opengl_contexts_cs` and empties the swapchain list,
  and the destroy step is queued after it, so it finds no context. In every other case the target is
  `swapchains[0]`, which is set.
- Lab on 1163: B168 in 0 of 8 Notepad runs (shipped about 1 in 6), no device-context-0 errors. d3d11, dxgi and dcomp
  failure lists are identical to shipped, 64/32-bit.
- Upstream: stock wined3d has the same pointer; a report with this reasoning is to go upstream.

## B185: dcomp holds the transform object of a visual's state (2026-11-30)

Wine `claude/dcomp-transform-hold` c59a8166, `dlls/dcomp/device.c` and `tests/dcomp.c`:

- `SetTransformObject` keeps the transform without a reference, as Windows does: the caller's count stays 1, measured.
  The pending and active states now hold it. The object counts its references and these holds in `total` and is freed
  when both are gone, so the count the application sees is unchanged.
- A hold is dropped under the device lock while the visual still references the device, so the device release in the
  free is never the last one.
- Test: Commit, release the transform (count 0), commit twice more. It passes on Windows 11 and Wine, 64/32-bit. The
  host run's other 20 failures are known (B195).

## B186: coremessaging keeps a queue alive while its window runs work items (2026-11-30)

Wine `claude/coremessaging-queue-ref` b65235e8, `dlls/coremessaging/dispatcher.c` and `tests/coremessaging.c`:

- The queue's window procedure references the queue around `WM_DQ_PROCESS` and `WM_TIMER`. A work item that released
  the last controller of a current-thread queue shut the queue down inline, which freed it inside `queue_process`.
- The loop then ends: the shutdown drains the remaining items itself (as on Windows), and the closed queue takes no
  new ones, so the next pop is empty.
- Test: a work item releases the controller. It passes on Windows 11 and Wine, 64/32-bit.

## B187: dxgi destroys a composition swap chain's window after its wined3d swapchain, on its own thread (2026-11-30)

Wine `claude/b187-dxgi-teardown` 6e517921, on the B169 pair. `dlls/dxgi/swapchain.c`:

- The last Release now destroys the composition window after `wined3d_swapchain_decref`, through
  `dcomp_destroy_window`. That means directly on the window's own thread, and with a posted `WM_CLOSE` otherwise.
- The window handle is saved first, because the swapchain may be freed by the decref.
- A composition window whose thread never handles messages still leaks until that thread exits, because the posted
  `WM_CLOSE` waits in its queue. That is no worse than before, when the cross-thread `DestroyWindow` failed outright.
- Before, `DestroyWindow` ran on the releasing thread, which fails and leaks the window when that thread is not the
  window's. It also ran before the queued presents and the release of the device context.
- Measured first (WE `tests/uwp/alpc/dcomp-lockorder-probe.cpp`): one thread holds `ID3D11Multithread` and calls
  BeginDraw while another commits. That deadlocks on Windows 11 as well, so the lock order is native and the dcomp,
  dxgi and wined3d lock hierarchy is unchanged. The swap chain variant passes on both.
- Lab on 1163 with the B168 fix: all menus 8 of 8, B168 0 of 8. Without it, B168 hit 3 of 6, so this change goes with
  or after the B168 fix.

## B188, B192: combase agile references and HSTRING sizes (2026-11-30)

Wine `claude/b188-combase-agile` 283ab671, 71f86a9b:

- `RoGetAgileReference` references the creating context.
- A failed delayed marshal keeps the object.
- `Resolve` clears its output first (measured) and never seeks a stream it does not have.
- `alloc_string` computes the size in 64 bits and fails when it does not fit `size_t`.
- Tests:
  - Resolve of an interface the object lacks: `E_NOINTERFACE` and NULL, as on Windows.
  - Resolve after the creating STA left: Windows `E_INVALIDARG`, Wine `RPC_E_DISCONNECTED` (todo).

## B189, B190, B192: wintypes PropertyValue arrays, maps, sizes (2026-11-30)

Wine `claude/b189-wintypes` 7c74145d, f77e3354:

- The `Get*Array` methods return the caller's copy (`CoTaskMemAlloc`).
- The array constructors and `Buffer(capacity)` refuse sizes that wrap.
- The iterator's `GetMany` writes at most `items_size`, moves on and reports what it wrote.
- NULL map values are safe.
- `Split` copies the second half.
- The multi-threaded map (PropertySet, ValueSet) has its own `IIterable`, which takes its view under the lock.
- The new tests pass on Windows 11, 64/32-bit.
- Still open (B190): the single-threaded map releases values under its lock.

## B191, B193: twinapi.appcore NULL objects, interop QueryInterface, agile state (2026-11-30)

Wine `claude/b191-twinapi-appcore` 3f4a5c09:

- DataPackage `SetData(NULL)` returns `E_POINTER` (measured), and the Uri getters ask the stored object for
  `IUriRuntimeClass` instead of casting it.
- The static lifetime map accepts NULL values and releases what it replaces or removes after leaving its lock.
- DataTransferManager's interop object answers only its own IID itself; it forwards every other QueryInterface to the
  object.
- The HSTRING and jump list vectors copy, append and remove at the end under their locks.
- The agile objects' string properties go through one lock (`agile_string_get`/`agile_string_set`, `core_view.c`).

## B152: a SceneFX node with a backdrop blur occludes nothing (2026-11-30; vendored SceneFX)

Vendored SceneFX (wexcomp `subprojects/scenefx`, listed in its `WEXCOMP-NOTES.txt`), `types/scene/wlr_scene.c`,
`scene_node_opaque_region`: a RECT or BUFFER node with `backdrop_blur` reports no opaque region (wexcomp 061de1e4, 11 lines
with the comment). Upstream counts an opaque blur node as occluding what is below it, so the scene is culled and not
drawn there; a blurred node below the opaque one (a Glass window under a tinted Acrylic window) samples those undrawn pixels,
the buffer's old content or black, and shows them as a dark halo (4 of 12 and 10 of 24 fresh compositors, and 12 of 12 with
the buffer filled black, red or gray before drawing). The cost is that the scene under a blurred opaque node is drawn
(overdraw under tinted windows; the CPU and context switches per frame were equal in the VM, a real GPU is not measured).
Details, probes and the upstream text: `docs/SCENEFX_OCCLUDED_BLUR.md`.

## B201: a restricted token's disabled user SID is deny-only (2026-11-30)

Wine `claude/b201-restricted-user` (on batch 1165's Wine eb9080f9; with B200), KNOWN_BUGS B201 (found by B165's tests).
Server protocol 1005.

- `server/token.c`: a token filtered with its user SID among the SIDs to disable (`CreateRestrictedToken`,
  `NtFilterToken`) gets `user_deny_only` (kept by its copies); `token_sid_present` then matches the user for deny ACEs
  only, so an allow ACE for the user grants nothing and the user is not the owner for the owner's implicit rights.
  Before, only groups became deny-only and the user always granted: a restricted token meant to narrow access did not.
  Such a token is no service account at all (`token_service_account` returns -1, so every system-role gate refuses
  it, the review's R1: a SYSTEM token with SYSTEM disabled, a sandboxed child's, cannot act as SYSTEM) and takes no
  desktop. The caller class still follows its groups: a token that keeps Administrators enabled is classed an
  elevated administrator, as it still passes Administrators' allow ACEs on Windows; a sandbox that wants less disables
  Administrators too.
- `server/protocol.def` (`get_token_sid` reply `attributes`; generated files), `dlls/ntdll/unix/security.c`: TokenUser
  reports `SE_GROUP_USE_FOR_DENY_ONLY` for such a token, as Windows does.
- Measured on Windows 11 (build 26300, the host): TokenUser attributes 0x10; TokenOwner unchanged; with the user's own
  allow ACE `FILE_READ_DATA` is denied; owner the user with an empty DACL, `READ_CONTROL` is denied; a deny ACE for the
  user still denies write while Everyone grants read.
- Test: advapi32:security `test_restricted_token_user` (those rows, both architectures).

## B200: NtImpersonateAnonymousToken (2026-11-30)

Wine `claude/b201-restricted-user` (with B201, the same protocol 1005), KNOWN_BUGS B200 (found by B165's tests):

- `server/token.c` (`token_create_anonymous`, request `impersonate_anonymous_token`), `server/protocol.def`,
  `dlls/ntdll/unix/security.c`: the thread impersonates a new anonymous logon token, as Windows 11 makes it
  (measured on the host): user, owner and primary group ANONYMOUS LOGON; no groups (Everyone does not include
  anonymous); no privileges; Untrusted integrity; an impersonation token at impersonation level, session 0; its default
  DACL 0xf01ff for Everyone and ANONYMOUS LOGON. Before, a stub returned `STATUS_NOT_IMPLEMENTED`.
- Test: advapi32:security `test_anonymous_token` (the token's contents; an Everyone entry grants it nothing, an
  ANONYMOUS LOGON entry does). B165's kernel32:pipe anonymous rows, skipped until now, run with it.

## B141: a display source keeps its position when its driver reports a single mode (2026-11-30)

`dlls/win32u/sysparams.c`, `add_modes` (Wine `claude/b141-single-mode-position`, 48339ed8, 7 lines): when the driver reports exactly one
host mode, `physical` is that mode, which carries no position, and the monitor rectangle derived from it lost its place in the
virtual screen (two Wayland outputs side by side, such as a headless or a nested compositor's, were both at (0,0)). The current
mode's position (`DM_POSITION`) is copied to `physical` in that case. Not a WineExplorer-only fault: stock Wine has the same
line; real outputs usually list several modes, which is why it is rarely seen. Test: `scripts/wexbuild-root/wayland-placement-cases.sh`
with two headless outputs (`CASE=move` stopped at "Win32 sees one monitor only" before; it now gets further and finds
the next faults, KNOWN_BUGS B208).

No Wine unit test is possible through a real driver: the monitor list comes from the driver's `UpdateDisplayDevices`, and
`user32:monitor` and `user32:sysparams` run on the test machine's own driver (winex11 reports several modes per output, so they never reach
the single-mode path). Trace evidence (`WINEDEBUG=-all,+waylanddrv,+system`, two headless outputs, before the fix):
`wayland_add_device_monitor name=HEADLESS-2 rc_monitor=rc_work=(1280,0)-(2560,800)` (the driver's rectangle),
`add_modes current 1280x800 32bits 60Hz ... at (1280,0), host_modes_count 1` (win32u receives the position), and then
`set_winstation_monitors   flags 0 virt (0,0)-(1280,800)` for that monitor (the rectangle derived from `source->physical`).
With the change that line reads `virt (1280,0)-(2560,800) dpi 96:1 raw (1280,0)-(2560,800)` and `wex-winctl monitors` lists
`0 0 1280 800` and `1280 0 2560 800`.

Checked on full WoW64 builds (2026-11-30, wexbuild, `--enable-archs=i386,x86_64`, the WineExplorer overlay assembled): Wine
development 2f580fd1 alone, then with the change (rebuilt incrementally from that build). `user32:monitor` and `user32:sysparams`, 64 and
32 bits, under Xvfb (`xvfb-run`, fresh prefix): the same failure, todo and skip lines before and after in all four runs (monitor: 40
failures, 39 todo at 64 bits and 38 at 32, 11 skipped; sysparams: 10 failures, 29 todo; the failures are the mode changes Xvfb does not
accept, `ChangeDisplaySettingsExA` returning -2). The two-output check: 2f580fd1 alone reports `0 0 1280 800` twice, with the change
`0 0 1280 800` and `1280 0 2560 800`.

Upgrade in place (review check, 2026-11-30): a prefix first started on 2f580fd1 alone, which stored the second output at (0,0), then
started with the change: `0 0 1280 800` and `1280 0 2560 800` at once, `set_winstation_monitors` `virt (1280,0)-(2560,800)`. With a
single host mode `get_virtual_modes` makes no virtual modes, so `current` stays the driver's (with its position) and is written over the
stored mode; no stale (0,0) stays, an installed system needs no fresh prefix. A fresh prefix gives the same result.

## B206, B207: protected process requests fail closed; extended process basic information (2026-11-30)

Wine `claude/b206-b207-process-protection` (19d8cb88 B207, f6f112c9 B206, on development 2f580fd1), two commits. Measured on Windows 11
(build 26300, 64- and 32-bit, own probe; the Windows 8 answers from the Codex session agree):

- **B207** (`ntdll: Accept PROCESS_EXTENDED_BASIC_INFORMATION ...`): `include/winternl.h` gains
  `PROCESS_EXTENDED_BASIC_INFORMATION` (Size, BasicInfo, the flag bits; 64 bytes on x64, 32 on i386), and
  `NtQueryInformationProcess(ProcessBasicInformation)` (`dlls/ntdll/unix/process.c`, the WoW64 thunk in
  `dlls/wow64/process.c`, `struct32.h`) fills it for a buffer of exactly that size: Size set (its input value is
  ignored, as on Windows), IsWow64Process for a 32-bit process on a 64-bit system, IsProcessDeleting once the process
  has exited, the other flags 0 (Wine has no protected, frozen, background, secure or subsystem processes). Any size
  other than the basic or the extended one returns `STATUS_INFO_LENGTH_MISMATCH` and leaves the buffer and the returned
  length alone, as Windows does. Behaviour change: a larger buffer used to get the basic structure written, with
  `STATUS_INFO_LENGTH_MISMATCH` and length 48; it now gets nothing. Every in-tree caller (kernel32, kernelbase, ntdll,
  dbghelp, ntoskrnl, taskmgr, winedbg) passes exactly `sizeof(PROCESS_BASIC_INFORMATION)`, so none relied on the
  partial write. The 48-byte call is unchanged. IsCrossSessionCreate stays 0. Why: programs probe the extended structure for the WoW64 and protection state of a
  process and gave up on Wine's mismatch. Upstream would want it: a documented structure Windows has filled since
  Vista.
- **B206** (`kernelbase: Refuse CREATE_PROTECTED_PROCESS instead of ignoring it.`): `CreateProcess` dropped
  `CREATE_PROTECTED_PROCESS` and started an ordinary process, reporting success. kernelbase now passes it on as
  `PROCESS_CREATE_FLAGS_PROTECTED_PROCESS`, and `NtCreateUserProcess` refuses it with `STATUS_INVALID_IMAGE_HASH`
  (error 577) once the image is known (errors about the image itself, a missing file or a non-image, come first, as on
  Windows) and before anything is created; a protected request never falls back to exec'ing a Unix binary, and a
  `PS_ATTRIBUTE_PROTECTION_LEVEL` asking for protection is refused the same way. `UpdateProcThreadAttribute` accepts
  `PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL` (a DWORD; other sizes `ERROR_BAD_LENGTH`), and `CreateProcess` answers as
  Windows does: without `CREATE_PROTECTED_PROCESS`, or with a level above `PROTECTION_LEVEL_PPL_APP` or
  `PROTECTION_LEVEL_NONE`, error 87; levels 0 to 8, error 577; `PROTECTION_LEVEL_SAME` starts an ordinary process
  (the caller is not protected either). `include/winbase.h` gains the `PROTECTION_LEVEL_*` constants. Nothing is
  started on a refusal and `PROCESS_INFORMATION` is zeroed, as on Windows. Why: a caller must never be told it got
  protection it did not get; programs that ask for a protected process expect 577 from an unsigned image and fall back.
  Not implemented: protected processes themselves, signature checks (a signed, protection-eligible image is
  unmeasured).
  **Fail closed, a compatibility change for programs:** before, Wine ignored the request and the program got an
  ordinary process that ran. Now every protected launch fails with 577, including one that Windows would start
  protected for a correctly signed, protection-eligible image (an antimalware service, a DRM or anti-cheat launcher).
  Such launches fail in Wine by design: Wine verifies no signatures and cannot provide protection, and pretending a
  process is protected when it is not is worse than refusing. A report of "launcher X fails with 577 /
  ERROR_INVALID_IMAGE_HASH" points here.

Tests: kernel32:process `test_ProtectedProcess`, ntdll:info `test_query_process_extended_basic`. Assembled WoW64 build on wexgpo2 under Xvfb against the 2f580fd1 base:
kernel32:process 0 failures at 64 and 32 bits (base 0); ntdll:info 0 at 64 bits, 1 at 32 bits on both base and branch
(the existing `ThreadIoPriority is unavailable`). On Windows 11 (64/32) the new tests pass; the files keep the base's
existing Windows failures (process.c `test_ProcThreadAttributeList` "mismatch", info.c 2 in an older test). Windows
measurements: the side-session notes `b206-b207-measurements.md`.

## X1 (stock part): a wait may belong to a waiter in another server, and a mutex owner may be one (2026-11-30)

Wine `claude/x1-remote-waiter-1167` (on batch 1167's `4ddfb9ac`; first reviewed as `claude/x1-remote-waiter` on 1165's `eb9080f9`), `docs/SESSION0_CROSS_SERVER.md` ("X1 design", Q3 and
its two conditions). Reviewed on its own before the rest of X1. No protocol change.

- `server/thread.c`: `check_wait`'s object loop becomes `check_wait_objects()` and `end_wait`'s body `finish_wait()`;
  a thread's wait and a remote wait both use them, so there is one copy of the wait semantics. `struct thread_wait`
  gets a remote waiter's identity, a completion callback and its context. `remote_wait_start()` builds a wait with no
  thread, no timeout and no APCs (the waiter's own server keeps those and cancels); `remote_wait_cancel()` withdraws
  it; `wake_up()` takes one branch per queue entry, `wake_thread()` for an entry with a thread and
  `wake_remote_wait()` for one without. `remote_wait_start()` refuses with `STATUS_NOT_SUPPORTED` when the server uses
  in-process syncs (`ntsync`), which are signaled without `wake_up()`; session 0 never does (X0 condition 3).
  It accepts events, mutexes and semaphores only, `STATUS_OBJECT_TYPE_MISMATCH` otherwise (the review's R1: other
  types' callbacks expect a waiter thread and would dereference NULL). `done()` runs inside `wake_up()`'s walk of an
  object's queue, so it may only record the status and queue the reply: it releases no object reference (the X
  layer defers that), waits, signals or wakes nothing, and never calls `remote_wait_cancel()` (asserted; R2).
- `server/mutex.c`: a mutex owner is a thread or a remote identity `(peer, tid)`, kept on a list of remotely owned
  mutexes; `do_grab`/`do_release` take either; `remote_mutex_grab`, `remote_mutex_release`, `remote_mutex_query` and
  `abandon_remote_mutexes` (one thread of a peer, or all of them when its server dies) are the X layer's entry points.
  The recursion count stays at the owner. In-process mutexes are refused (`STATUS_NOT_SUPPORTED`). The peer is
  compared as a pointer, so the X layer abandons a peer's mutexes before it frees the peer.
- `server/thread.h`: `struct remote_owner`, `remote_wait_done_fn` and the declarations.

Why upstream Wine does not need it: a stock prefix has one wineserver, so every waiter and every mutex owner is a
thread of that server. WineExplorer runs session 0 and each user's session in separate servers, and `Global\`
events, mutexes and semaphores live in session 0's; a session's thread waiting on one, or owning one, is in another
server. Upstream would need this only if it ever shared objects between servers.

Test: Wine's own `kernel32:sync`, `ntdll:om`, `ntdll:sync`, `kernel32:thread` and `kernel32:process` at 64 and 32
bits, unchanged by the factoring (the local path): all pass with 0 failures on wexgpo2 (2026-11-30), as do the
suite sections `s0_base` and `s0_xsection`; the remote path is exercised by X1's suite section `s0_xsync`.

## X1: Global\ events, mutexes and semaphores across Wine servers (2026-11-30)

Wine `claude/x1-xlayer-1167` (on the stock part above, on batch 1167's `4ddfb9ac`), `docs/SESSION0_CROSS_SERVER.md`
("X1 design", draft 2 and its addendum, the reviews' C1, C2, R1, R2, G1, A1). Session link version 12, server
protocol 1006.

- `include/wine/wex_session0.h`: `WEX_SESSION0_VERSION` 12; `WEX_X_TYPE_EVENT`, `_MUTEX`, `_SEMAPHORE`;
  `WEX_X_SYNC` (13), `WEX_X_WAIT` (14), `WEX_X_ACK` (15) and their structs; `struct wex_x_sync_info`; the wait cancel
  body (`WEX_X_CANCEL_THREAD_GONE`/`_GIVE_BACK`); the wait caps (1024 per peer, 4096 per account, 16384 objects).
- `server/session0_xsync.c` (new): session 0's open and creation of the three types (no `SeCreateGlobalPrivilege`,
  as measured on Windows; the creator's descriptor checked; a mutex created owned is owned by the caller's identity,
  its thread id checked against the peer's leases), `WEX_X_SYNC`'s operations; a session's stand-in (`x_rsync`: the
  type's descriptor, B183's proxy descriptor, set_sd refused), its create/open and operation calls
  (`x_sync_call`/`x_sync_result`), and its waits (`x_wait_route`: one wait call for a pure remote wait, reused across
  re-selects of the same wait, cancel-then-decide; step 5: a mixed wait-any rewritten in place, a local winner gives a
  raced grant back; a thread's end withdraws its waits and abandons its remote mutexes).
- `server/session0_x.c`, `session0_x.h`: `WEX_X_SYNC` served and cached (never done twice on a resend), `WEX_X_WAIT`
  served (`remote_wait_start`; the reply queued by `done()` on a zero-delay timer, R2), cached until its own
  `WEX_X_ACK` (the low-water mark skips waits), given back if undelivered (A1: an abandoned mutex goes back
  abandoned); waits outside the in-flight budget, `CANCEL` always sent; a peer's mutexes abandoned before it is freed;
  `x_peer_owns_id`, `x_opening_peer`, `x_last_call`; lab hook variables (0 unless the lab build sets them).
- `server/session0_xsection.c`: the global kind's table gains the three types; `x_object_result` dispatches X1's
  calls; the reply operation answers `wex_x_sync_info` for them; `x_default_creation_sd` and `x_proxy_set_sd` shared.
- `server/event.c`, `mutex.c`, `semaphore.c`: `x_global_event/_mutex/_semaphore` (session 0's create or open in the
  global `\BaseNamedObjects`), `x_event_op`, `x_semaphore_op`, `remote_mutex_give_back`; the create and open handlers
  route a `Global\` name in a session to session 0 (one call each).
- `server/thread.c`, `thread.h` (the holder hooks, reviewed on their own): `wait_on_handles` routes a wait on stand-ins
  (one `session0_client` branch; `x_wait_route`'s fast path is a look at each object's ops); `check_wait` and
  `thread_timeout` hold a timeout or user APC behind a pending wait call's cancel (`x_holder`, a flag test);
  `kill_thread` calls `x_thread_end`.
- `server/session0.c`, `session0.h`: `session0_id_leased_to`. `server/object.h`: the declarations.
- `server/protocol.def`: `x_sync_call`, `x_sync_result` (generated files).
- `dlls/ntdll/unix/sync.c`: `NtCreate/OpenEvent`, `Mutant`, `Semaphore` wait for the call on `STATUS_PENDING`
  (`global_object_result`, X5's); `NtSet/Reset/PulseEvent`, `NtReleaseMutant`, `NtReleaseSemaphore` and the three
  queries fall back to `remote_sync_op` when the stock request answers `STATUS_OBJECT_TYPE_MISMATCH` (a stand-in).
- `server/wex_x0lab.c` (lab build only): `x1 delay|lastref|waits`.

Why upstream Wine does not need it: one wineserver per prefix; `Global\` names need no other server.

Deviations (KNOWN_BUGS): B204, a mixed wait-all is refused; B210, `s0_xsync_ntsync` cannot run, and on an ntsync
kernel a mixed wait-any is refused until M2's hint loop is built; `SignalObjectAndWait` with a stand-in as the
object to signal fails (no `signal` op; a FIXME for later).

Test: suite sections `s0_xsync` (both ways, 64 and 32 bits: events, auto-reset, PulseEvent on both sides, mutex
holding, recursion and abandonment, semaphores, wait-all, timeouts, APCs, access, names, `Local\`, mixed wait-any in
both orders, mixed wait-all refused, the wait cap, session 0's restart under an INFINITE wait), `s0_xsync_ntsync`
(skipped, B210) and, in the lab build, `s0_x1lab` (R2, G1, kernel and user APC races, a local winner racing a
semaphore, auto-reset event and abandoned mutex grant); Wine's own sync, thread and process tests.

## B208: zone positions through the output layout, and the echo of the driver's own request (2026-11-30)

`dlls/winewayland.drv` (`display.c`, `wayland_zones.c`, `waylanddrv.h`; Wine `claude/b208-move-position`, ca5b6853cb8; `wayland_zones.c` is
this project's, `display.c` and `waylanddrv.h` are stock files): the zone's coordinates (the compositor's logical space) and Win32's
pixels were converted with `map_point_to_surface` / `map_point_from_surface`, one factor from the origin, which is right only while every
output has the same scale. `wayland_output_layout_map` converts from the origin of the output the point is on (the physical origins are the
ones `UpdateDisplayDevices` uses, `output_info_array_arrange_physical_coords`), with the surface's scale as the factor (the surface's number as it always was), except when it and that output's own scale differ by 0.005
or more and another output has exactly the surface's scale: then the output's own scale is the factor. Without that last rule
the window across two outputs thrashes; when the two agree within the tolerance the surface's exact number is used and not width over logical
width (1.50059 for 1280 pixels at 1.5), so with one output nothing differs from the calculation before this function (review R1). The earlier
wording: the output's own scale as the factor, except when the surface's
scale and that output's disagree and no other output has the surface's scale: then the surface has not caught up with the output (or the
output with the surface, the two events arrive in either order) and the surface's scale is the factor, as before; the shell's conversion
and the hosted frames' hold need both directions to use the surface's number meanwhile. A window across two outputs is told by another
output having exactly the surface's scale. A scale change of one output while another keeps the old scale looks the same and is not
covered. (A first version used the surface's scale for 2 s after an output's change, then until the surface caught up: a traced loaded
run showed the surface's event arriving before the output's, so a timer cannot say which came first.) The first version used the
surface's scale always: a window across two outputs of different scales then never settled (the surface's scale is that of the output the
compositor judges it to be on, which depends on the position, which was converted with that scale: 14,000 position messages in 30 s,
`CASE=dpimove`); a second used the output's scale always and failed the scale cycle (below). A position the compositor reports back that is one of the positions this driver
requested (`zone_requests` in the surface, at most 8) moves nothing; the echo of the newest request ends the matter and clears the
older ones, so a window the user drags back to where an older request put it is a move like any other, and an older request's echo
that arrives before the newest's (stale: the compositor answers in order) does not undo the newer move. 8 is a bound on requests in
flight, a request being answered within a frame or two. A position of the compositor's own (not in the list) also clears the list: the
compositor is not echoing the older requests any more, and a later report equal to one of them (a clamp to a corner the program once
asked for, a drag back) is a move like any other (review E1). `CASE=dragback` (a plain window asks for (0,0), is dragged to (500,500) and
back with a virtual pointer): both drags reach Win32, 3 of 3 runs, and also without the clearing: this compositor echoes every request, also
a redundant one, so the newest echo clears the older ones by itself; the clearing is for a compositor that does not. Lock order:
`wayland_output_layout_map` takes `output_mutex` inside a window's data lock; nothing holding `output_mutex` (the output handlers,
`UpdateDisplayDevices`, the zone setup) takes a window's data, so it is a leaf lock. Tests (headless, my lab, Wine 2f580fd1 + B141 + this): `wayland-placement-cases.sh
CASE=move`: the window stays at (1340,60) on the 150% output and back restores (150,100) (before (397,18) or (2010,90)); `wayland-scale-cycle.sh`
with the plain window and with a hosted foot, 2 runs each, 5/5 and 9/9 as without the change; `CASE=max` on one output 14 pass, 5 fail as without
it (the hosted restore). The version that took the output's scale as the factor from the first moment passed the move case and failed the
scale cycle (the plain window's top left moved by 1.5 at 150%): the baseline passes, so it was the change. With the final rule (ca5b6853cb8):
`CASE=dpimove` (scripts/dpimove.c under Wine, four awareness variants: every one completes, 80 log lines, the window at (1380,100) on
monitor 2), `CASE=dragback` 3 of 3, `CASE=move` (the position), `wayland-scale-cycle.sh` 3 runs each, plain 5/5 and hosted foot 9/9.
Under heavy CPU load (16 busy loops) the hosted foot's scale cycle fails in some runs with and without this change (the window at its logical
place at 150%); the rate in small samples was 3 to 5 of 8 with the change and 2 to 4 of 8 with the old calculation, so a load-sensitivity of the
hosted frame, not shown to be caused by this change, and not understood.
Not done: the size of a window moved to an output of another scale (KNOWN_BUGS B209); `docs/WINDOWS_MONITOR_DPI.md` has what Windows and
Wine do.

## B209: a window's size follows its own surface's scale (2026-11-30)

`dlls/winewayland.drv/wayland_surface.c` (Wine `claude/b209-window-scale`, f7d3b96301e, on the B208 branch): the surface's scale handler posts the
registered `WineExplorer.WaylandScaleChanged` message to `Shell_TrayWnd` with the window in lParam (the window got it itself before, and nothing
else sees it), and the first scale of a surface also sets the property `__wex_placement_scale_120` (`WEX_WAYLAND_PLACEMENT_SCALE_PROP`, include/wexwayland.h) (the scale the window's placement is in) unless the window has
one. Coupled change in `src/dlls/wexshell` (`linux_windows.c`, `systray.c`): `scale_window` converts from the window's `__wex_placement_scale_120` (`WEX_WAYLAND_PLACEMENT_SCALE_PROP`, include/wexwayland.h) to its
`WEX_WAYLAND_SCALE_PROP` (the global scale only for a window with neither) and claims the new value before moving the window and also for windows
that keep their own policy (minimized, maximized, fullscreen); `wex_window_scale_changed` converts one window when the tray gets the message with
a window in lParam. Without the claim before `SetWindowPos` a plain window was converted twice (702 instead of 468 wide), and without it for the
maximized window its restore was converted by the stale ratio. Tests (headless, two outputs, my lab): plain window moved to HEADLESS-2 467 wide
(wanted 468), back 311; `wayland-scale-cycle.sh` hosted foot + plain 10 runs, 9 of 9 each; `CASE=dpimove` 9/9; `CASE=dragback` 3/3 (`OUTPUTS=1`);
`CASE=max` plain 9/9, hosted foot 5 fail as before (B208 (b)). A hosted foot moved across outputs is still not resized (KNOWN_BUGS B209).
Two outputs both at 100% with HEADLESS-1 cycled to 150% and back, the window on HEADLESS-1 (review T2, `SECOND_OUTPUT=1 wayland-scale-cycle.sh`, headless): 3 of 3 runs
pass without any tracking of the outputs a surface is on (wl_surface.enter, tried: it changed nothing). The gap remains in the short moment the
surface's scale and the output's differ while another output has the surface's old scale: unmeasured. Not covered either: an output's
transform (the stock arrangement ignores it too).

## B216 step 0: WTSQueryUserToken in session 0 gives no token (2026-11-30)

- `dlls/wtsapi32/wtsapi32.c`: `WTSQueryUserToken` fails with `ERROR_NO_TOKEN` (1008) when the caller is in session 0
  of the system tier (`ProcessIdToSessionId` gives 0). The semi-stub returned the caller's own token for any session;
  for a service in session 0 that is SYSTEM's token, so a service starting "the user's" process (Office
  Click-to-Run's fallback, B215, B216) would start it with service rights. 1008 is Windows' answer for a session
  without a logged-on user. A plain prefix (its programs are in session 1) and a user's session keep the stock
  behaviour.

Why upstream Wine does not need it: there is no session 0 with services apart from the user.

Until B216's step 2 (a service starting a process in a user's session, a design for the reviewer and the owner),
no service in session 0 can get a user's token.

Test: suite section `s0_wts` (session 0, 64 and 32 bits: the console session's and a named session's token give
1008, with no handle; the standard user's session still gets its own token).

## dwrite: colour glyph runs with image formats Wine cannot draw; COLR version 1 reported (2026-11-30)

Wine `claude/dwrite-colorglyph-formats` (f4c43d33, eb5c996a on 016e58de), from the Seagull Fluent Icons font work.

- `dlls/dwrite/font.c` (`create_colorglyphenum`): image formats outside TrueType, CFF and COLR are dropped with a one-time
  FIXME instead of failing with E_NOTIMPL; a request without COLR then answers DWRITE_E_NOCOLOR. WinUI asks
  `TranslateColorGlyphRun` for all formats (0xff) before drawing a run, so with any font that has a COLR table (Seagull) it
  drew nothing: Notepad's icons were blank. Measured with `tests/uwp/alpc/dw-glyph-probe.c`: Windows answers
  DWRITE_E_NOCOLOR (0x8898500c) for an icon run, now Wine too.
- `dlls/dwrite/opentype.c` (`opentype_get_glyph_image_formats`): a COLR version 1 table adds
  `DWRITE_GLYPH_IMAGE_FORMATS_COLR_PAINT_TREE`, as on Windows (`test_GetGlyphImageFormats` failed four times with Seagull
  installed). Paint trees are still not drawn.

Scope: any program drawing with a font that has a COLR table hits both, whatever the shell; both changes act as Windows
does.

Test: `dlls/dwrite/tests/font.c` (`test_TranslateColorGlyphRun`, formats 0xff: S_OK for a colour run, DWRITE_E_NOCOLOR for
a run without colour glyphs; runs where Segoe UI Emoji exists): passes on Windows 11 64/32; dwrite:font under Wine 64/32
167044 tests, 0 failures, with Seagull installed; Notepad draws its icons with Seagull.

## B98: msxml3's XPath unary minus (2026-12-01)

Wine `claude/b98-xpath-unary` 7c8f207e:

- `dlls/msxml3/xpath.c` (`xpath_push_unary_step`): the step's `ch2` is set to -1, as libxml2's `PUSH_UNARY_EXPR`
  does. `xpath_push_step` zeroes a new step, so a unary step had `ch2` 0, and `XPATH_OP_PLUS` (which evaluates `ch2`
  when it is not -1) evaluated step 0 again for every unary minus: an extra value stayed on the stack and `=` or `!=`
  compared the wrong pair. `-1 = -1`, `0 = -0`, `2 - -1 = 3` and `number('-1') = -1` were false; `-1 = (0 - 1)` and
  `-1 < 0` happened to be right. Reviewed by Codex (read-only, 2026-12-01): no findings; the other unary steps (sort,
  all, not) never read `ch2`. Upstream WineHQ master has the same code (checked 2026-12-01: the latest commit to
  `xpath.c` is 2e688758 of 2026-11-11), and no merge request fixes it.
- Test: `dlls/msxml3/tests/domdoc.c` `xpath_test`, seven rows with a unary minus. They pass on Windows 11 (msxml3, 64
  and 32 bit, 0 failures in `domdoc`); stock Wine fails all seven, fixed Wine passes `domdoc` with 0 failures on both
  architectures (wexgpo2, the batch 1171 pin's msxml3 built alone).
- Not changed: `--1` (msxml3 on Windows refuses it with E_FAIL; Wine and msxml6 accept it).
## B63: an msiexec the elevation broker started with no frozen package opens only cached packages (2026-12-01)

Wine `claude/b63-msi-doc-none` (b9f56c46, c94f2115, 5607323b, df1da7fd), with WineExplorer `claude/b63-msiexec-unfrozen` (the
broker). Reviewed by Codex in three rounds; rounds 1 and 2 found the gaps the later commits close.

- `dlls/msi/package.c`: `msi_broker_froze_a_file` is also TRUE when `WEXELEVATE_DOC_NONE` is set, which the broker
  sets for every msiexec it starts without a frozen package (it used to set nothing, and msi took that as "not started
  by the broker" and opened any package). Such an msiexec opens no package, patch or transform file but the Installer
  cache's. `MSI_OpenPackageW` refuses a package the broker did not freeze before it downloads or parses it. A recache
  (`REINSTALLMODE` with `v`) copies to a new file in the Installer directory, checks it, then replaces the cached
  package with `MoveFileExW`: a refused copy used to stay in the cache, where the next maintenance run used it. A recache
  of the cached package itself copies nothing. Each copy is made writable before the check, so a refused copy of a
  read-only source can be deleted (it stayed, and any file in the Installer directory counts as cached); a copy that
  cannot be made writable is refused.
  `msi_create_empty_local_file` fails when all 65536 names are taken instead of handing out an existing file.
- `programs/msiexec/msiexec.c`: `/y` and `/z` (msiexec loads the DLL itself, outside msi) fail with 5 when the broker
  started the process (`WEXELEVATE_DOC_PATH` or `WEXELEVATE_DOC_NONE` set). msiexec's own parser decides, so `""/y`,
  which the broker reads as one argument and msiexec as two, is covered.
- Why upstream Wine does not need it: there is no elevation broker; the variables are never set.
- Measured on a lab build (wexgpo2, msi and msiexec of the 1171 pin with these changes, wine-gecko's x86_64 package):
  with `WEXELEVATE_DOC_NONE=1`, `msiexec /i` of a new package fails with 1392 and installs nothing, `/x` by an
  unfrozen path fails with 1392, `/x {product-code}` uninstalls, `/y` and `""/z` fail with 5 (1 without the variable:
  the DLL does not exist); without the variable the install works. A recache under a frozen path with a wrong hash
  fails with 1392 and leaves the cached package byte for byte, with no extra file in the Installer directory; with the
  right hash it succeeds and the cache holds the checked copy. A refused first copy of a read-only source leaves no
  file in the Installer directory.
- The broker's side (`src/programs/wexelevate/main.c`): msiexec is recognised once per request (`classify_msiexec`,
  `req->msiexec`) by name, trailing dots and spaces dropped, or by the SHA-256 of the machine's system32 or syswow64
  msiexec.exe; a reference that exists but cannot be hashed fails the request. `doc_of`, the `/y` `/z` refusal and
  the environment all use it. The standard-user launch (lab only, `WEXELEVATE_E1S18`) sets the same variables
  (`standard.c`, through `env_with_doc`); measured as a compile check only (both ABIs, lab and shipping defines).
- Not covered: registered patches still open from their `LocalPackage` path (HKLM, administrators only), unchecked as
  before; `MsiAdvertiseProductW` is unimplemented.
## B65: a profile below HKEY_USERS cannot be deleted or renamed (2026-12-01)

Wine `claude/b65-hive-root-delete` (6dc1f2db, a652f521), `server/registry.c`, `delete_key` request handler: a key whose
parent is `\Registry\User` (each profile and its `_Classes`) is refused with `STATUS_CANNOT_DELETE`; the `rename_key`
handler refuses it with `STATUS_ACCESS_DENIED` (a rename moved the profile away just as well). On Windows each profile
is a hive root, and no caller can delete one. LocalService and NetworkService have full control of their own profile
(Windows does the same), DELETE included, so a service could empty its profile and delete the root. The server's own
deletions (hive loads and unloads) do not go through the handler and are unchanged.

- Why upstream Wine does not need it: upstream has no per-account profile descriptors (WineExplorer's elevation work
  adds them); the server user owns every key.
- Test: suite rows `c3_LocalService_service_cannot_delete_profile_root` and
  `c3_NetworkService_service_cannot_delete_profile_root` (section c3: the service opens its own profile with DELETE;
  `NtDeleteKey` gives `0xc0000121`; before the fix, by reading, `0xc0000022` from the subkey check). Lab probe on
  a plain prefix: deleting an empty key directly below `HKEY_USERS` gives `0xc0000121`, a rename gives 5, and its subkeys still delete and rename (64 and 32 bit; wineboot of a new
  prefix unchanged).
## B83: every server saves the key permissions it loaded (2026-12-01)

Wine `claude/b83-save-key-sd` (7035aa9a), `server/registry.c` `save_subkeys`: a key's stored security descriptor (the
`#sd=` line) was written only by session 0, while every server reads it. A hive saved by any other server lost each
permission set on its keys: a plain prefix, or a user's hive that the user's own server keeps. Now every server writes
it, as Windows keeps a key's descriptor in its hive. Session 0 is unchanged. Stock Wine ignores the line (unknown key
options are skipped). Strict loading, which refuses it, reads only session 0's managed hives.

- Why upstream Wine does not need it: upstream saves no key permissions at all; that is a WineExplorer addition (system
  tier). Upstream has the same loss for any permission an application sets, a candidate if the format goes upstream.
- Measured on a lab build (wexgpo2, Wine 02a65bd0 with this change, plain prefix, 64 and 32 bit): the DACL
  `D:P(A;;KA;;;WD)(A;;KR;;;BU)` set on `HKCU\Software\B83Test` reads back the same after a server restart (stock: the
  default descriptor); a new prefix after `wineboot -i` has no `#sd` lines, and `wineboot -u` works.

## services: the SCM's access checks stay on when the elevation key cannot be opened (2026-12-01)

Wine `claude/services-elevation-fail-closed` (1422dfde, base a9bbe92e), `programs/services/rpc.c`
`access_checks_enforced`: any `RegOpenKeyExW` failure turned the SCM's access checks off. Now only a missing key
(`ERROR_FILE_NOT_FOUND`) means "no elevation helper", as in ntdll's `is_elevation_helper_unset`; any other failure
keeps them on. Found by the inventory of the switch's readers for docs/ELEVATION_SWITCH_DESIGN.md (B84), which
replaces this reader later.

- Why upstream Wine does not need it: upstream has no elevation switch.
- Measured on a lab build (wexgpo2, 1171 pin services.exe with this change, plain prefix): builds; with the switch
  unset `sc query eventlog` reports RUNNING as before. With it set, `sc query` prints nothing on stock and fixed
  builds alike (a plain prefix with the switch set and no broker; not changed here). The failing-open case (an open
  error other than a missing key) was not produced in the lab.

## B84, B115: the elevation switch is a boot setting with one source (2026-12-01)

Wine `claude/b84-b115-elevation-switch` (efa57f69, on `claude/services-elevation-fail-closed`, base a9bbe92e). Design:
docs/ELEVATION_SWITCH_DESIGN.md.

- `server/registry.c`: `elevation_helper_unset()` answers from a fixed value once one is set (`elevation_fix`).
  Session 0 fixes it at the end of `init_registry`. A plain prefix reads its live tree, as before. A new request,
  `get_elevation_policy` (`server/protocol.def`, protocol 1007), answers from it.
- `server/session0.c`, `include/wine/wex_session0.h` (link version 13):
  - The `SESSION_ID` reply carries the policy (`flags`, `WEX_SESSION0_ELEVATION_ENFORCED`).
  - `struct wex_session0_hive_save` grows with the reply, with a size check, because the hive link reads saves into
    a reply buffer.
  - A user's server takes the policy at its first registration and keeps it.
  - A relink to a session 0 with another policy, or with unknown bits, shuts the server down
    (`shutdown_master_socket`).
- `dlls/ntdll/reg.c`, `ntdll.spec`, `include/winternl.h`: `__wine_elevation_enforced()` around the request. A failed
  request counts as enforced.
- `dlls/ntdll/loader.c`, `dlls/kernelbase/process.c`, `dlls/advapi32/security.c`, `dlls/msi/custom.c`,
  `dlls/shell32/shlexec.c`, `programs/services/rpc.c`, `programs/taskmgr/procpage.c`: call it instead of reading
  the key.
  - shell32 still checks the value for an invalid configuration.
  - A value removed while enforcement stays on counts as configured.
  - The services fail-closed fix above is replaced by this call.
- Why upstream Wine does not need it: upstream has no elevation switch.
- Measured on wexgpo2:
  - Own WoW64 build, Wine efa57f69 assembled with this branch's src.
  - Suite section `reg_elev_switch`: 7 passed.
    - The switch removed at run time leaves session 0 and new user servers enforcing.
    - ntdll agrees with the server, 64 and 32 bit.
    - A limited HKLM write is still denied.
    - A relink with another policy ends the session; with the same policy it keeps it.
    - A new logon after the restart gets the new value.
  - Groups `reg`, `c3`, `own`: 153 passed.
  - Plain prefix (1171-pin lab build with the change), 64 and 32 bit: the answer follows the hive, and the SCM answers
    with the switch off.

## Stored key descriptors of any valid size read back (2026-12-01)

Wine `claude/sd-size-limit` (247fe08f, base a9bbe92e), `server/registry.c` `load_key_option`. The reader refused a
`#sd` line over 65536 bytes, but the writer saves whatever descriptor a key has, and a valid one can be larger: two
ACLs of up to 0xffff bytes each, plus an owner and a group. The limit is now the largest valid descriptor.

- Found by Codex in the B83 review.
- Measured (lab build, plain prefix with B83's writer): a 2730-ACE DACL (descriptor 65608 bytes) came back as the
  default descriptor after a server restart. With this it reads back whole, from 64-bit and 32-bit programs.

## sc asks only for the access each command needs, and reports as Windows does (2026-12-01)

Wine `claude/sc-least-access` (head 25924c96, base a9bbe92e), `programs/sc/sc.c`.

- **Fault:** sc opened the service manager with `SC_MANAGER_ALL_ACCESS` for every command. With elevation enforced, a
  limited user's `sc query` failed with error 5 and printed nothing: the error went to a debug channel.
- **Fix:** as Windows' sc does:
  - It asks for `SC_MANAGER_CONNECT` (`SC_MANAGER_CREATE_SERVICE` for `create`), and each service only for the right
    the command needs.
  - It prints `[SC] <call> FAILED <n>:` with the system's message.
  - It prints `[SC] <call> SUCCESS` after create, delete, description and failure.
- **Measured** (lab build, plain prefix, elevation switch on):
  - `sc query eventlog` reports RUNNING (before: nothing, exit 5).
  - `sc stop eventlog` prints `[SC] OpenService FAILED 5: Access denied.`
  - With the switch off, `stop` works as before.
  - The 32-bit sc behaves the same.

## B113, B48: a user's server waits for session 0's last save at its exit (2026-12-01)

Wine `claude/b113-hive-exit-wait` (head 23270cde, base a9bbe92e), `server/session0.c` `session0_client_exit`.

- **Fault:** the wait for session 0's last save of the user's hive ended at the first 2 s of silence. Session 0 can be
  busy for seconds at a logon (B26), so the greeter's save of the last user's name was lost.
- **Fix:** the wait ends when session 0 answers, when it is gone, or after 30 s of silence, as the registration
  waits.
- **Measured:** the row `st_server_exit_waits_for_a_busy_session0` (wexgpo2) fails without the fix and passes with
  it.

## The user's hive is in use while a launcher-started server serves it (2026-12-01)

Wine `claude/hive-in-use-guard` (58331fc9, base a9bbe92e): `server/session0.c` (`session0_hive_file_in_use`,
`write_user_hive`), `server/session0.h`, `server/fd.c` (`open_fd`, `set_fd_name`).

- **Windows** (measured on Windows 11 with `scripts/hive_in_use_probe.c`): a loaded NTUSER.DAT or UsrClass.dat opens
  only for `FILE_READ_ATTRIBUTES`.
  - Read, write and delete opens fail with 32.
  - Replacing the file with another fails with 5.
  - Renaming its folder fails with 32.
- **Fault:** the user's own programs could write `user.reg` while session 0 held the hive, and plant a `#sd` line
  after session 0's last save. Session 0 trusted it at the next logon, over its own descriptors for the policy trees.
- **Change** (launcher-started servers only; plain prefixes unchanged):
  - The server refuses any client open of the `user.reg` it serves, or of its temporary file, except for the
    attributes (`STATUS_SHARING_VIOLATION`).
  - It refuses a rename or link over them (`STATUS_ACCESS_DENIED`).
  - It refuses an open of its prefix directory for deletion (`STATUS_SHARING_VIOLATION`).
  - Files are matched by device and inode.
  - The temporary file is always a new one (`O_EXCL`).
- **Not covered:** native code that calls Linux itself (docs/TOKEN_SECURITY.md, T5).
- **Measured** (wexgpo2, own build; suite rows `st_user_hive_in_use_as_on_windows_64` and `_32` in `s0_hive`):
  - The probe gives the Windows lines, 64 and 32 bit.
  - Before the change, read, write and delete opened.
  - The whole `s0` group passes.

## B104: a session 0 pipe's server sees its bridged client as the client asks; effective only (2026-12-02)

Wine `claude/b104-bridge-sqos` (7e05cc99, on `claude/b84-b115-elevation-switch` efa57f69): `server/session0.c`,
`server/session0.h`, `include/wine/wex_session0.h` (link version 14), `server/named_pipe.c`, `server/token.c`
(`token_duplicate_effective`), `server/security.h`, `dlls/ntdll/unix/security.c`, `dlls/kernel32/tests/pipe.c`.

- **Fault:** a pipe opened through the session 0 bridge (T5.2) reached session 0's server with no quality of service,
  so the server impersonated any bridged client at the highest level it could have. A client asking for
  identification (event log, accounts service, any session 0 service an administrator's program reaches) handed over
  an impersonation token.
- **Change:**
  - The PIPE request carries the opener's quality of service after its access (session link version 14; unknown
    bits are refused). Session 0 records it on both ends of the bridge, so ImpersonateNamedPipeClient caps the level
    as for a local client (B147).
  - Effective only (EffectiveOnly, or no quality of service, whose default it is on Windows): the impersonation copy
    leaves out the client's disabled privileges, local pipes included.
  - ntdll: TokenPrivileges with a buffer too small for the count fails with STATUS_BUFFER_TOO_SMALL also for a token
    without privileges (an effective-only copy can have none).
- **Windows 11** (`scripts/b164-pipe-probe.c` impserve/implevel, local pipe): no quality of service gives
  impersonation with 1 of a standard user's 5 privileges; identification gives identification; impersonation keeps
  all 5; EffectiveOnly gives 1; anonymous gives no token (1347); delegation gives 3 (Wine caps at 2).
- **Not covered:** a dynamic client is seen across the bridge as at its open (the bound token is a copy); disabled
  groups are kept (not measured).
- **Measured** (wexgpo2, own build): suite `s0_bridge` six `b104_*` rows pass (the first fails before the change);
  kernel32:pipe only the nine known failures (B170), its two effective-only `todo_wine` removed.

## B89: the shell's policy values, the machine's first (2026-12-02)

Wine `claude/b89-shell-policy` (a9c01190, base a9bbe92e): `dlls/shell32/shpolicy.c`, `shellord.c`,
`shfldr_mycomp.c`, `openwith.c`, `dlls/shlwapi/ordinal.c`, `dlls/comdlg32/filedlg.c`, `programs/explorer/desktop.c`,
new test `dlls/shell32/tests/restrict.c`. WineExplorer: `src/include/wexshellpolicy.h`, `src/dlls/gpedit/policies.c`.

- **Windows 11** (`scripts/shell_policy_probe.c`, SHRestricted with HKLM and HKCU redirected):
  - The machine's value when it exists (0 included), else the user's, else 0. No OR: the machine's NoDrives 1 over
    the user's 4 gives 1.
  - A machine key without the value does not hide the user's value.
  - Any type is read raw into four bytes (a REG_SZ "1" gives 0x31; a 2-byte value counts); longer counts as absent.
  - SHRestricted keeps the first value for the process's life.
- **Fault:** the readers combined the two hives six ways (OR, HKCU first, HKLM first, HKLM key hides HKCU, HKCU
  only) and two kept a value for the process's life.
- **Change:** every reader follows the measured rule. They read each time, unlike Windows, so a Group Policy refresh
  reaches running programs (deliberate).
- **Measured:** `shell32:restrict` (12 cases) passes on Wine 64/32 and on Windows 11; `shell32:shellole` and
  `shlwapi:ordinal` unchanged.

## B177: a new object's descriptor is checked at creation (2026-12-02)

Wine `claude/b177-new-object-sd` (base a9bbe92e): `server/object.c` (`new_object_sd_allowed`), `server/token.c`
(`sd_check_new_object`'s label error, SeRelabelPrivilege in the administrator token).

- **Windows 11** (`scripts/new_object_sd_probe.c`, standard user, an event, a registry key and a named pipe):
  - an owner the token may not assign: 1307;
  - a label above the token's: 1314 (the token holds no SeRelabelPrivilege); X5 measured 1299 for an elevated
    token, which holds it disabled;
  - an audit entry without SeSecurityPrivilege: 1314;
  - opening an existing key with such a descriptor works.
- **Change** (while elevation is enforced; plain prefixes unchanged): `create_object_with_name` and
  `create_object_without_name` check a new object's descriptor with `sd_check_new_object` against the effective
  token. Objects the server makes for itself (no current thread) are not checked.
- **Not covered:** files (their descriptor only sets Unix modes), and processes, threads and tokens created with a
  caller's descriptor.
- **Measured** (wexgpo2): `s0_hive` `b177_*` rows pass 64/32 (fail before); `s0_xsection` (X5) passes.

## B94: a new process gets its token's descriptor; labels on processes (2026-12-02)

Wine `claude/b94-process-sd` (base a9bbe92e): `server/process.c`, `server/token.c` (`token_set_process_sd`,
`create_security_label_sd`'s policy, the label masks in `check_object_access` and `token_access_check`),
`server/security.h`, `dlls/sechost/security.c`.

- **Fault:** a process its creator gave no descriptor had none. GetSecurityInfo made one up (Administrators), and
  check_object_access granted any access to an object without a descriptor before the integrity check, so a Low or
  AppContainer process could open a Medium process of its user for anything.
- **Windows 11** (`scripts/process_sd_probe.c`):
  - A new process's descriptor is the token's owner and group, its default DACL, and its integrity as a label with
    no-write-up and no-read-up.
  - A Low process may open its Medium parent for query-limited, synchronize and terminate; query, VM read and
    write, duplicate handle and READ_CONTROL give 5.
- **Change** (while elevation is enforced):
  - `create_process` gives a process with no descriptor after the system role's one from its token. A token with no
    default DACL gives a NULL DACL with the label.
  - The integrity checks keep a right the type maps from all three generic rights (READ_CONTROL excepted): Wine's
    process mapping adds PROCESS_QUERY_LIMITED_INFORMATION to its read and write rights.
  - sechost prints labels (`ML`, NW/NR/NX) for LABEL_SECURITY_INFORMATION; the label entries only when the SACL was
    not asked for.
- **Threads** (Wine 071a4faa): a thread gets its process token's descriptor the same way; a Low process may
  open a Medium thread for query-limited and synchronize only (measured). The label masks come from the type's own
  generic mapping, passed to `token_access_check` apart from the mapping used for the ACEs.
- **Measured** (wexgpo2): `s0_hive` `b94_*` rows pass 64/32 (fail before); advapi32:security has only the known
  B170 failures.

## B41: a machine-root file or directory created with a descriptor keeps the system group's bits (2026-12-02)

Wine `claude/b41-create-sd` (f9814213, base a9bbe92e): `server/file.c` (`create_file`, `sd_has_deny`).

- **Fault:** a file or directory created with a descriptor got its Unix mode from the owner's and Everyone's ACEs
  only. A folder an elevated administrator created on the machine root for SYSTEM and NetworkService (Office's
  licensing folder) became mode 2000, and CreateDirectory itself failed with 5 (the server could not open it).
- **Change:**
  - When the parent is a setgid directory (the new object takes its group), the group bits come from the ACEs for
    SYSTEM, the service accounts, Administrators and Everyone (`sd_system_group_mode`, as `file_set_sd` already
    does).
  - When the DACL gives the creator (the Unix owner, in the system group) nothing and denies nothing, it keeps the
    group's bits.
- **Deviation:** the system group stands for an elevated administrator as well, so the administrator may also write
  in such a folder; Windows refuses it, because the DACL names only SYSTEM and NetworkService.
- **Accepted:** the parent is looked up apart from the create; whoever can swap a component of the creator's path
  in between already decides where the file goes.
- **Measured:** suite `c7_s4` `b41_*` passes; before the change the folder was 2000 and CreateDirectory failed.

## B52: a session 0 status notification ends at once when its service handle is closed (2026-12-02)

Wine `claude/b52-notify-wake` (945f96eb, base a9bbe92e): `programs/services/rpc.c` (`remote_notify_thread`).
The watch waits on the notification's event with the 250 ms timeout instead of sleeping; closing the service handle
sets that event. The 250 ms polling stays.

## A pipe reports its client's id until DisconnectNamedPipe (2026-12-02)

Wine `claude/bugfix-round5` (1a903f70 and 34e0e23d, base f93ccfd2): `server/named_pipe.c` (`pipe_end_disconnect`,
`pipe_end_get_connection_attribute`, `named_pipe_open_file`, `pipe_bridge_accept`).

- **Fault:** a pipe end forgot its client's process id and session when either end closed, and after
  DisconnectNamedPipe it still answered; `kernel32:pipe` failed 10 checks (B170).
- **Windows** (`kernel32:pipe`): the server end reports the client's id and session also after the client closed its
  end (the closing state); DisconnectNamedPipe clears them. Then the client end answers ERROR_PIPE_NOT_CONNECTED, the
  server end ERROR_NOT_FOUND for its client's id and still its own id.
- **Change:**
  - Only DisconnectNamedPipe clears a local client's id, lease and session (this replaces "A disconnect clears the
    client's pid, lease and session" of the B112 hardening above).
  - While it reports the id, the server end holds a reference on that client's process (`client_held`), so the id
    cannot name a later process (ids are freed with the process).
  - A bridged client's id is still cleared when either end closes: its lease guards only the block, and another
    process of the same server could get the id once the client has exited (Codex review).
  - A disconnected client end answers `STATUS_PIPE_DISCONNECTED` for every attribute; a disconnected or listening
    server end answers `STATUS_NOT_FOUND` for `ClientProcessId`.
- **Left:** GetNamedPipeServerSessionId is still the stub (the caller's own session): `pipe.c` 3667/3668 stay todo,
  and a client of a session 0 pipe reads its own session there.
- **Measured** (wexgpo2): `kernel32:pipe` 0 failures, 64 and 32 bit; ten todo markers removed.

## ACCESS_SYSTEM_SECURITY needs SeSecurityPrivilege also without a DACL (2026-12-02)

Wine `claude/bugfix-round5` (ab661280): `server/token.c` (`token_access_check`, `check_object_access`).
An object with a NULL DACL or no descriptor granted ACCESS_SYSTEM_SECURITY with everything else, so a token without
SeSecurityPrivilege enabled could read and set its SACL (`advapi32:security` 7099, a registry key). Now it fails with
`STATUS_PRIVILEGE_NOT_HELD` whatever the DACL, as on Windows. Measured: `advapi32:security` 7062, 7085 and 7099 pass,
64 and 32 bit (two todo markers removed).

## B134: an elevated token is owned by Administrators (2026-12-02)

Wine `claude/bugfix-round5` (e88065b6, c8febbce): `server/token.c` (`create_owner_dacl`, `token_set_owner_dacl`,
`token_create_admin`, `token_make_full`, `token_apply_filter`, `token_apply_link_policy`).

- **Windows 11** (host, `tokenowner.c` probe, 2026-12-02):
  - Limited token: owner the user; default DACL user and SYSTEM all, the logon read and execute (0xa0000000).
  - Elevated (linked) token: owner BUILTIN\Administrators; default DACL Administrators and SYSTEM all, the logon
    read and execute; Administrators 0xf.
  - An elevated token filtered with LUA_TOKEN (CreateRestrictedToken): owner the user, default DACL unchanged,
    Administrators 0x10, elevation type Full, High, TokenIsElevated 0.
- **Change:**
  - `token_create_admin` gives the full token the owner Administrators and the default DACL Administrators and
    SYSTEM all, its user read and execute; the other tokens keep the user and its DACL. Safe Mode's
    `token_make_full` does the same.
  - Session 0's link policy, when the owner is no longer an enabled group, gives the user's owner and DACL back
    together.
  - LUA_TOKEN resets the owner to the user and keeps the default DACL; the UAC filtered groups become deny-only and
    nothing else (0x10; they were 0x19, mandatory and owner).
- **Deviations:**
  - The logon's entry names the user: every token of a server has the same logon SID (S-1-5-5-0-0), and an entry
    for it would reach other users' programs through session 0. `advapi32:security` 6659 ("DACL shall not
    reference token user if it is different from token owner") would fail if it ran elevated; the batches run it
    limited.
  - LUA_TOKEN made a token Limited and Medium until round 7 (the section "LUA_TOKEN keeps the elevation type").
  - The primary group stays S-1-5-21-0-0-0-513 for a local user outside a link (Windows: the machine's 513).
- **Effect:** objects an elevated program creates without a descriptor, and its processes (B94), are owned by
  Administrators, and a limited program of the same user gets read and execute on them, not all.
- **Measured** (wexgpo2, plain prefix, 64 and 32 bit): the probe shows the shapes above (logon entry as the user);
  `advapi32:security` has only the 4 root-only failures (B170).

## The item menu's Open With and Send To ids (2026-12-02)

Wine `claude/bugfix-round5` (57638ecf and e409bb57): `dlls/shell32/openwith.c`, `dlls/shell32/shlview_cmenu.c`.
Both submenus were inserted with InsertMenu(MF_POPUP), so their items' ids were the submenus' handles
(`shell32:shlfolder` 4737). Each submenu's item now takes the id after its commands; the returned maximum includes
it. Both menus are added only when the caller's range holds their fixed ids, and Send To keeps at most 127 entries,
so its ids end before Open With's (Codex review). Measured: `shell32:shlfolder` 0 failures, 64 and 32 bit.

## GetNamedPipeServerSessionId reports the pipe server's session (2026-12-02)

Wine `claude/bugfix-round6` (3b68f38c, base e409bb57): `server/named_pipe.c` (`struct pipe_end` `server_session`,
`init_pipe_end`, the server end's creation, `named_pipe_open_file`, `pipe_bridge_accept`, `pipe_bridge_open_remote`,
`pipe_end_get_connection_attribute`), `dlls/kernel32/sync.c` (`GetNamedPipeServerSessionId`).

- **Fault:** GetNamedPipeServerSessionId was a stub that returned the caller's own session, so a client of a session
  0 pipe read its own session (`kernel32:pipe` 3667/3668 todo).
- **Change:** the server end records the session of the process that created it (its token's; unknown without a
  token), the client end gets it at connect, and a client end bridged from a session to a pipe of session 0 gets 0.
  kernel32 asks the server for the `ServerSessionId` attribute; an unknown session fails with `STATUS_NOT_FOUND`
  (0 would be session 0's, the answer a service trusts most).

## A session's client of a session 0 pipe: the server's id and its disconnect (2026-12-03)

Wine `claude/bugfix-round6` (19f7cd92): `server/named_pipe.c` (`pipe_bridge_open_remote`, `pipe_bridge_accept`,
`pipe_bridge_closed`, `pipe_bridge_poll_event`, `pipe_end_disconnect`), `server/session0.c` (the PIPE request,
`pipe_request`, `session0_open_pipe`), `server/session0.h`, `include/wine/wex_session0.h` (the reply's `flags`).
WineExplorer: `scripts/b164-pipe-probe.c` modes `endserve`, `endclient`; `s0_bridge` rows
`bridge_client_gets_the_server_process_id_and_disconnect`, `bridge_server_close_stays_a_close`,
`bridge_32bit_client_gets_the_disconnect`.

- **Fault** (Codex review; design by Qwen): GetNamedPipeServerProcessId on a session's client end of a pipe that
  session 0 serves answered 0 (session 0's open reply carried no server id). A DisconnectNamedPipe in session 0
  reached the client only as the socket's end, so the client end was closed (`ERROR_BROKEN_PIPE`, still answering,
  data kept) instead of disconnected.
- **Windows:** one namespace; the client gets the server's process id, and after the server's disconnect reads and
  attribute queries fail with `ERROR_PIPE_NOT_CONNECTED` (unread data is dropped), as Wine's local pipes already do
  (`kernel32:pipe`).
- **Change:** the reply's `flags` word (0 in a PIPE reply until now; no version change) carries the id of the process
  that made the server end. Session 0's ids come from blocks no session's server has (R6), so the id names no process
  in the session; it stays after the server closes, as a local one. Session 0's bridge sends a length that is no
  message (0xffffffff) ahead of the socket's end when its server end disconnects and no message is half sent; the
  session's bridge disconnects its client end with `STATUS_PIPE_DISCONNECTED`, as a local disconnect. Session 0 takes
  that length from no session (a client cannot disconnect a server end): there it ends the connection as before.
- **Left:** a client with 4 MB or more unread when the disconnect comes still sees a close (the bridge stops reading
  at that much, as for data). Round 7 looked for a small fix and found none (Qwen's analysis, checked here):
  - in-band: session 0's socket then holds part of a message, so a length mark after it can never be parsed, and
    treating any end mid-message as a disconnect would misread a plain close;
  - `MSG_OOB` on the AF_UNIX socket (Linux 5.15+, `CONFIG_AF_UNIX_OOB=y` on the lab's 6.18 kernel): the
    out-of-band byte counts against the same buffer, and a send on a full socket fails with EAGAIN (`oob.c`,
    2026-12-03) — the full socket is this very case.
  - The fix that works is a second socket per bridge for the disconnect notice alone (session 0 writes one byte
    there; the user side polls it and disconnects its client end with `STATUS_PIPE_DISCONNECTED`, discarding the
    unread data as Windows does: DisconnectNamedPipe discards it, a plain close keeps it and the reads then end with
    ERROR_BROKEN_PIPE). It touches `session0_open_pipe`, the link's SCM_RIGHTS passing and `struct pipe_bridge`
    (about 60 to 100 lines); not done in round 7.
- **Measured:** 2026-12-03 on wexgpo2: `s0_bridge` passed (28 checks, the three new rows, 64 and 32 bit), then
  `wex-run.sh full` passed (557, 76 and 347 checks); `kernel32:pipe` 0 failures, 64 and 32 bit.

## A folder shown by its localized name is renamed by that name (2026-12-03)

Wine `claude/bugfix-round6` (cab19c6e): `dlls/shell32/shfldr_fs.c` (`GetDisplayNameOf`, `SetNameOf`),
`dlls/shell32/tests/shlfolder.c` (`test_LocalizedNames`). Builds on the fork's LocalizedResourceName display (the
`shfldr_fs.c` row of the shell table).

- **Fault:** the editing name was the file name, and a rename moved the directory while the folder kept showing the
  localized name, so the rename looked ignored (`shell32:shlfolder` 2324 todo).
- **Windows 11** (host, `locfolder.c`, IShellFolder only): SHGDN_FOREDITING returns the localized name;
  SetNameOf without SHGDN_FORPARSING writes the new name into LocalizedResourceName (also over an indirect
  `@module,-id` string) and keeps the directory's name, returning a pidl whose name is the new one; with
  SHGDN_FORPARSING it renames the directory and leaves desktop.ini alone. Windows also turns the folder's system
  attribute into read-only.
- **Change:** as measured, except the attribute change, which is not done. The 2324 todo is removed and the rename
  is tested.
- **Measured:** 2026-12-03 on wexgpo2: `shell32:shlfolder` 0 failures, 64 and 32 bit.
- **Round 7** (Wine 5480faeb; `dlls/ntdll/unix/file.c` `XATTR_DIR_ATTRIBS_MASK`, `parse_samba_dos_attrib_data`,
  `fd_set_dos_attrib`, `fd_set_file_info`; `dlls/shell32/shfldr_fs.c` `SetNameOf`; `dlls/shell32/shlfolder.c`
  `SHELL32_GetItemAttributes`; tests `kernel32:directory` `test_ReadOnlyDirectory`, `shell32:shlfolder`):
  - Windows 11 (host, `dirattr.c` and the test itself, 64 and 32 bit): the localized rename turns SYSTEM into
    READONLY and keeps HIDDEN; a directory keeps READONLY and files can still be created in it; a read-only folder
    reports no SFGAO_READONLY; removing a read-only directory fails with ERROR_ACCESS_DENIED.
  - Stock Wine dropped READONLY on a directory (only HIDDEN and SYSTEM went into the `user.DOSATTRIB` xattr). A
    directory's READONLY now goes into the xattr, never into the Unix mode, so the directory stays writable. The
    rename marks the folder; the shell reports SFGAO_READONLY for files only.
  - **Left:** Wine's shell still reads desktop.ini of a folder with neither attribute (Windows does not; kept for
    file systems without xattrs).
- **Round 7, a read-only directory** (Wine 190e2482; `server/fd.c` `dir_is_readonly`, `set_fd_disposition`,
  `open_fd`; `server/file.c` `create_file`; `dlls/ntdll/unix/file.c` `NtCreateFile`; tests `kernel32:directory`
  `test_ReadOnlyDirectory`, `ntdll:file` `test_readonly_directory_create`):
  - Windows 11 (host, `rodel.c`, `rocreate.c`, 64 and 32 bit): removing a read-only directory fails with
    ERROR_ACCESS_DENIED, also when it is not empty (read-only is checked first); opening it delete-on-close fails
    the same way; FILE_DISPOSITION_IGNORE_READONLY_ATTRIBUTE deletes it. A directory created read-only with
    NtCreateFile keeps the attribute (0x13 with hidden) and files can be created in it.
  - The server reads a directory's read-only attribute from the `user.DOSATTRIB` xattr (where ntdll keeps it) for
    the disposition and the delete-on-close open. A new directory is created writable (it was 0555 when created
    read-only) and ntdll stores its read-only attribute in the xattr. The `kernel32:directory` todo is removed.
  - **Measured:** 2026-12-03 on wexgpo2: `kernel32:directory`, `ntdll:directory`, `shell32:shlfolder` 0 failures;
    `kernel32:file` (7), `ntdll:file` (8), `shell32:shlfileop` (1) the same failures as before; 64 and 32 bit.
  - **Measured:** 2026-12-03 on wexgpo2: `kernel32:directory`, `ntdll:directory`, `shell32:shlfolder`,
    `shell32:shellpath` 0 failures, 64 and 32 bit; `kernel32:file` (7), `ntdll:file` (8) and `shell32:shlfileop`
    (1) fail exactly as before the change (root ignores the Unix mode).
- **Round 7, PathMakeSystemFolder** (Wine a0ec5132; `dlls/shlwapi/path.c` `SHLWAPI_UseSystemForSystemFolders`,
  `PathMakeSystemFolderW`, `PathUnmakeSystemFolderA/W`; `SetNameOf` calls it; test `shlwapi:path`
  `test_PathMakeSystemFolder`):
  - Windows 11 (host, `psf.c`, 64 and 32 bit, no UseSystemForSystemFolders value): PathMakeSystemFolder clears
    SYSTEM and sets READONLY, HIDDEN stays; PathUnmakeSystemFolder clears READONLY and SYSTEM, HIDDEN stays. The
    documented rule: the shell reads desktop.ini only of a folder with READONLY or SYSTEM, and
    `HKLM\Software\Microsoft\Windows\CurrentVersion\Explorer\UseSystemForSystemFolders` (DWORD 1) selects SYSTEM.
  - Stock Wine (and ReactOS) cleared HIDDEN in both, kept READONLY on unmake, and read the value backwards: an
    absent value selected SYSTEM. The value now counts only when present and nonzero.
  - **Measured:** 2026-12-03 on wexgpo2: `shlwapi:path` and `shell32:shlfolder` 0 failures, 64 and 32 bit.

## The server's pipe attributes are pipe attributes; Windows' error codes (2026-12-02)

Wine `claude/bugfix-round6` (75e06551, 2b02cb2a): `include/winioctl.h` (`FSCTL_PIPE_GET_PIPE_ATTRIBUTE`,
`FSCTL_PIPE_GET_HANDLE_ATTRIBUTE`), `server/named_pipe.c` (`pipe_end_disconnect`, `pipe_end_get_connection_attribute`,
`pipe_end_ioctl`), `dlls/kernel32/sync.c`, tests in `dlls/ntdll/tests/pipe.c` (`test_pipe_attributes`) and
`dlls/kernel32/tests/pipe.c`.

- **Windows 11** (host, `pipeattr` probes, exported APIs only, both ends, 64 and 32 bit):
  - `FSCTL_PIPE_GET_PIPE_ATTRIBUTE` answers ServerProcessId and ServerSessionId; `FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE`
    ClientProcessId and ClientSessionId. Each fails the other's names, ClientComputerName of a local pipe and unknown
    names with `STATUS_NOT_FOUND`; `FSCTL_PIPE_GET_HANDLE_ATTRIBUTE` fails all of them the same way.
  - An output buffer of 0 or 2 bytes: `STATUS_BUFFER_TOO_SMALL`, but an unknown name fails first (the handle FSCTL
    too); a name without its terminating null, or none: `STATUS_INVALID_PARAMETER`, on all three FSCTLs.
  - kernel32's GetNamedPipeServerSessionId, GetNamedPipeServerProcessId and GetNamedPipeClientProcessId without a
    buffer fail with ERROR_INSUFFICIENT_BUFFER.
- **Change:** the server answers the two FSCTLs as above (it answered every name on the connection FSCTL, unknown
  names with `STATUS_ILLEGAL_FUNCTION` and a short buffer with `STATUS_INFO_LENGTH_MISMATCH`). kernel32 asks for the
  server's attributes with the pipe FSCTL and passes no output size without a buffer. The handle FSCTL validates the
  name and then fails every name with `STATUS_NOT_FOUND` (nothing sets handle attributes; it was
  `STATUS_NOT_SUPPORTED`). Every caller in the tree goes through kernel32.
- **Change** (Codex review): a client bridged from a session to a pipe of session 0 kept its id but lost its session
  when it closed, unlike a local client; the session (it names no process) now stays until DisconnectNamedPipe. Its
  id still goes on close: its lease guards only the id block, and the id could name another process later.
- **Left** (Codex review, from before this round): through the session 0 bridge, ServerProcessId of the bridged
  client end was 0 and a remote DisconnectNamedPipe reached it as a close; fixed in 19f7cd92 (the next section).
- **Measured:** 2026-12-03 on wexgpo2: `kernel32:pipe` and `ntdll:pipe` 0 failures, 64 and 32 bit (five todo
  markers removed: 3463, 3478, 3620, 3667, 3668; `ntdll:pipe` with 6ed8c343, which expects Windows 11's
  FILE_READ_ATTRIBUTES on a SYNCHRONIZE client). The new ntdll test's expectations pass on Windows 11, 64 and 32 bit.

## LUA_TOKEN keeps the elevation type (2026-12-03)

Wine `claude/bugfix-round7` (49aae6a7): `server/token.c` (`lua_filtered`, `token_full_elevated`,
`privilege_is_lua`, `token_apply_filter`, `token_make_filtered`, `token_make_full`, `get_token_info`,
`security_set_thread_token`, `token_check_assign_primary`, `token_impersonation_level`),
`dlls/kernelbase/process.c` (`is_elevation_required`), `dlls/ntdll/unix/sysrun.c` (`sysrun_safe_shell_gate`,
`sysrun_client_holds_system`), `dlls/ntdll/unix/process.c` (`unix_child_drops_group`); test `advapi32:security`
`test_lua_token`.

- **Windows 11** (host, `elevprobe.c`, 64 and 32 bit): CreateRestrictedToken with LUA_TOKEN keeps the elevation type
  and integrity (an elevated token stays Full and High, a limited one Limited and Medium), makes Administrators
  deny-only (0x10), keeps only SeChangeNotify, SeShutdown, SeUndock, SeIncreaseWorkingSet and SeTimeZone, keeps the
  linked token and TokenVirtualizationAllowed, and reports TokenIsElevated 0. A Full token narrowed any other way
  (Administrators deny-only, restricting SIDs, DISABLE_MAX_PRIVILEGE, all three, Low or Medium) stays elevated.
- **Fault:** Wine made a LUA token Limited and Medium (round 6 deviation) so that gates reading "Full" as "elevated"
  kept it out.
- **Change:** the filter keeps type and label, cuts the privileges and marks the token `lua_filtered`;
  `token_make_filtered` (the logon's limited half) sets Limited and Medium itself; `token_make_full` clears the
  mark. TokenIsElevated and the assignment and impersonation gates (primary token, thread token, pipe client) use
  `token_full_elevated` (Full and not filtered), so a filtered Full process may not assign or impersonate an
  elevated token without the privilege (Codex and Antigravity reviews). CreateProcess asks TokenIsElevated, so a
  filtered Full process gets ERROR_ELEVATION_REQUIRED for a requireAdministrator program. The system group needs
  Administrators enabled (unchanged); the safe-shell gate now asks the server's rule (`keep_group`) instead of the
  type, and dropping the group also sees a saved system gid (`getresgid`; Codex review).
- **Unchanged, by type:** registry virtualization (Full: none, as Windows), the loader's `elevate_token` (a filtered
  token is not raised to its linked one), `get_admin_token` in shell32 and msi (the linked token of a Full token is
  the limited one).
- **Deviations:** the broker and `msi_install_through_broker` elevate only a Limited caller: a filtered Full caller
  is refused (ERROR_NOT_SUPPORTED) where Windows would prompt. A group disabled through CreateRestrictedToken's
  SidsToDisable reads 0x19 (Windows 0x10; pre-existing).
- **Left** (Codex review): the in-process group drop follows the server's token change, so other threads of a
  process that lowers itself keep the Unix group until the drop (hostile code inside the process only);
  `ProcessWineGrantAdminToken` (explorer's desktop, a TCB caller under enforcement) keeps the raised access.
- **Measured:** 2026-12-03 on wexgpo2: the probe's TokenIsElevated column matches Windows in every row;
  `advapi32:security` only the 4 root-only failures; `kernel32:process`, `ntdll:info`, `kernel32:pipe` 0 failures;
  64 and 32 bit.

## A sandbox loses the system group (2026-12-02)

Wine `claude/bugfix-round6` (5d883674, b481c183, 76d38ca3; server protocol 1009): `server/token.c`
(`token_is_unrestricted_primary`, `token_is_elevated`, `token_keeps_system_group`, `get_token_info`),
`server/sysrun.c` (`sysrun_process_created`), `server/process.c` (`new_process`), `server/protocol.def` (`new_process`
and `get_token_info` replies `keep_group`), `dlls/ntdll/unix/process.c` (`NtCreateUserProcess`, `spawn_process`,
`fork_and_exec`, `unix_child_drops_group`, `__wine_unix_spawnvp`), `dlls/ntdll/unix/sysrun.c` and `unix_private.h`
(`sysrun_must_drop_group` removed). WineExplorer: the c2 rows `c2_sandbox_child_loses_system_group_64/_32` and
`c2_unix_child_follows_token_64/_32` (`scripts/sysrun_server_probe.c` modes `sandbox-children`, `child-files`,
`native-children`).

- **Fault** (Codex review): a process with the system group that started a child with a token derived from its own
  (Administrators deny-only, restricting SIDs, Low integrity, an AppContainer) gave the child the group and the
  server's raised file access. The ntdll gate dropped the group only for an explicit token that was not Full, and
  the server's gate only asked for Full; without enforced elevation the server cleared nothing.
- **Windows 11** (host, `elevprobe.c`, tokens derived from the linked full token): Administrators deny-only,
  restricting SIDs, DISABLE_MAX_PRIVILEGE, Medium and Low labels all stay TokenElevationTypeFull and TokenIsElevated;
  only LUA_TOKEN gives TokenIsElevated 0. The access checks keep such sandboxes out of C:\Windows; Unix file access
  makes none of those checks, so here the group must go.
- **Change:** the server decides on the new process's own token after inheritance and the primary conversion:
  - `token_keeps_system_group`: an unrestricted SYSTEM token; with enforced elevation an elevated administrator's
    (Full, Administrators enabled); without it any administrator's token (they all are; their type still says
    Limited, as in stock Wine). "Unrestricted" means primary, no restricting SIDs, no AppContainer, the user not
    deny-only, at least Medium.
  - `new_process` returns the answer; ntdll drops the Unix group in the child before the exec otherwise (also for a
    child that inherits the token of a process that lowered its own), and `sysrun_process_created` clears the raised
    access by the same answer whenever the system role is active, with or without enforced elevation.
  - A Unix program runs without a token but with its starter's Unix group: it keeps the group only when the token it
    would run with keeps it, the designated parent's or the starter's own (`get_token_info` answers
    `token_keeps_system_group`), in `NtCreateUserProcess` and `__wine_unix_spawnvp` (Codex: both passed the group on
    after the starter lowered its own token, and to the child of a narrowed designated parent). An explicit token,
    or no answer, drops it; a group that cannot be dropped fails the start like a failed exec.
- **Left:** a running process that lowers its own token, or whose token is replaced (`ProcessAccessToken`), keeps
  its Unix group and raised access; its children, Windows or Unix programs, do not (round 7 below). LUA_TOKEN
  alignment: done in round 7 (the section "LUA_TOKEN keeps the elevation type").
- **Measured:** 2026-12-02 on wexgpo2: the c2 rows passed (12 checks); 2026-12-03 `wex-run.sh full` passed with
  round 6 (557, 76 and 347 checks).
- **Round 7, a running process** (Wine 418fd7f6; `server/token.c` `set_token_integrity_level`, `server/process.c`
  `processes_lose_system_group` and the ProcessAccessToken branch of `set_process_info`, `dlls/ntdll/unix/process.c`
  `sysrun_drop_group_if_lowered`, `dlls/ntdll/unix/security.c` TokenIntegrityLevel, `dlls/ntdll/unix/server.c` and
  `thread.c` `started_suspended`; test `ntdll:info` `test_process_token`; WineExplorer c2 rows
  `c2_lowered_process_loses_system_group_64/_32`, `sysrun_server_probe.c` mode `self-lower`):
  - Windows 11 (host, `selflower.c` and `runtoken.c`, 64 and 32 bit): ProcessAccessToken on a running process, the
    caller itself or a child, fails with STATUS_NOT_SUPPORTED; a child whose initial thread never ran takes the new
    token. Integrity can be lowered, not raised.
  - A token lowered below Medium (TokenIntegrityLevel) stops keeping the group: the server takes the raised access
    of every process running with it, and a process that lowered its own token drops its Unix group right after the
    call (setresgid to the real group, as a child does). ProcessAccessToken is refused for another process once it
    ran; a suspended child given a token that does not keep the group drops it when first resumed (`wait_suspend`),
    and the server takes its raised access at the swap.
  - **Deviation:** a process may still set its own token (Windows refuses): the loader's `elevate_token` needs it.
  - **Left:** another process lowering a running process's token through a token handle takes the raised access at
    once, but that process's Unix group stays until it lowers its own token (reaching it needs a system APC, a
    protocol change).
  - **Measured:** 2026-12-03 on wexgpo2: `ntdll:info`, `kernel32:process` 0 failures; `advapi32:security` (4) and
    `ntdll:file` (8) fail as before (root-only); 64 and 32 bit.
- **Round 7, wow64** (Wine 6e2e8987, `dlls/wow64/process.c`): ThreadIoPriority, implemented in ntdll by 1ed7b9fe
  (2026-11-28), was missing from the WoW64 thunks, so a 32-bit program got STATUS_INVALID_INFO_CLASS (`ntdll:info`
  2585 on i386). Both the query and the set list pass it now; i386 `ntdll:info` 0 failures.
## B213: a hosted frame's layout request waits for the shell's conversion (2026-12-01)

`dlls/winewayland.drv/wayland_wex.c` (`wayland_wex_update_hosting`), `wayland_surface.c`, `waylanddrv.h`, `include/wexwayland.h` (Wine `claude/b213-hosted-scale-hold`,
e1621ea19ca, on the B209 branch; `wayland_wex.c` is this project's, the others stock files with a few lines): after an output scale change the
hosted frame's native client is not asked for a layout until the shell has converted the Win32 placement. The shell (`src/dlls/wexshell/linux_windows.c`,
`scale_window`) writes the property `WEX_WAYLAND_PLACED_SCALE_PROP` (`__wex_placed_scale_120`) after it has moved the window, next to the earlier
claim (`WEX_WAYLAND_PLACEMENT_SCALE_PROP`, written before the move); the driver sets both with the surface's first scale and waits until the
placed property is the surface's scale, at most 2 s (an error is logged: a shell that does not convert is a bug), then applies the old test (the frame's
client rectangle unchanged since the last request, which is also what applies without a shell). Coupled changes: the driver depends on the shell writing the
property (without it the 2 s wait runs); wexcomp's layout transaction (branch `claude/b208b-hosted-restore`) is what the request goes to. Tests are in
KNOWN_BUGS B213 (hosted foot scale cycle 40/40 and 74/75), B214 (`CASE=move` 9/9) and B208 (b) (`CASE=max` 10/10).
Follow-up (2026-12-03, Codex review): the move that converts the window runs the driver's hosting update before the mark
exists, and a waiting update schedules no retry, so the shell refreshes the frame once after writing the mark
(`scale_window`, `SetWindowPos` with `SWP_FRAMECHANGED | SWP_ASYNCWINDOWPOS`; WineExplorer only).

## win32u: DragFullWindows defaults to on (2026-12-03)

`dlls/win32u/sysparams.c` (Wine `claude/wayland-b208` 0e728731, one line): the `SPI_GETDRAGFULLWINDOWS` default is TRUE,
as on Windows (Wine had FALSE). Without a registry value a window was dragged as an outline.

## wexcomp: the kept hosted group's cap fires on a timer (2026-12-03)

wexcomp `src/protocols/wex-scene.c` (branch `claude/b208b-cap-timer` 8d23cf64, on 526370d4): the 2 s cap on keeping a
hosted group whose frame's maximized state changed (KNOWN_BUGS B208 (b)) was checked only on the next native commit, so
a client that never commits again kept the group forever; a `wl_event_loop` timer (`keep_timer`) now drops it after 2 s
and is disarmed whenever the keep ends (`keep_clear`) and on scene destruction.

## winewayland.drv: a toplevel's scale follows the output it is on by Windows' rule (2026-12-03)

`dlls/winewayland.drv` (`display.c` `wayland_output_scale_for_rect`, `wayland_surface.c` `choose_scale` and
`wayland_surface_update_scale`, `window.c` `wayland_surfaces_choose_scale` and `WM_WAYLAND_CHOOSE_SCALE`,
`wayland_output.c`, `waylanddrv.h`; Wine `claude/b208-scale-choice` 0c68fee1, eb92cacb, 13b64928, 568b7127, 24b5baf7).
Stock Wine applies the compositor's fractional-scale hint, which wlroots and SceneFX send for the output with the
largest VISIBLE area of the surface. Windows assigns a window the monitor with the largest intersection of its window
rectangle, occlusion ignored, a tie keeping the current monitor (`docs/WINDOWS_MONITOR_DPI.md`, rule 1). With two outputs
a maximized hosted frame whose border overhung a 150% output, its 100% part covered by an opaque native client, flipped
between 1.0 and 1.5 hundreds of times (KNOWN_BUGS B208 (b)). The driver now chooses a toplevel's output and scale by
Windows' rule when the window intersects two outputs or more; the output is chosen again only when the window's top
left moved or it left the output, and for every toplevel when an output's state changes (output done). On one output the
compositor's hint is kept (a live change of that output's scale reaches the window as the hint first, before the
output's own events; the rule there made a hosted frame drift 18 px in the one-output scale cycle), unless the hint was
held while the window intersected two outputs or more (`preferred_scale_overhang`, cleared by the next hint): then the
rule decides, so a restored maximized frame does not take the 1.5 of its overhang. Other roles keep the hint.
Review fixes (aab05987, Antigravity review): the output is recorded on one output too (a tie later keeps it, and a resize
or restack no longer posts a new choice); a window on no output (minimized at -32000) keeps its scale instead of taking
an overhang's hint; only toplevels are asked to choose again; removing an output chooses again; the scale of a rotated
output compares the longer sides (the driver otherwise ignores `wl_output` transforms, as stock Wine); the initial scale
properties are rounded like the hosting check; the 2 s conversion wait uses 32-bit tick arithmetic and is reset while the
window is maximized or fullscreen.

## winewayland.drv: zone placement echoes and state changes (2026-12-03)

`dlls/winewayland.drv/wayland_zones.c` (Wine `claude/wayland-perf` d6847c7d, c4ca18b8): a zone placement the compositor
has already reported for the window is not requested again (each request costs the compositor a layout and the window a
configure), and the reported position is forgotten when the toplevel's state changes (maximized, fullscreen), whose
zone position is not the window's place.

## dwmapi: DwmFlush returns at the next refresh (2026-12-03)

`dlls/dwmapi/dwmapi_main.c` `DwmFlush` (Wine `claude/wayland-perf` b3c88c27, 759e745c). With the compositor's frame
clock, DwmFlush waited for a new composed frame for at most two refresh periods; an idle compositor composes nothing,
so idle calls took two periods, where Windows 11 returns at the next vertical blank (one period, measured). It now
waits for a new frame until the next refresh on the last composed frame's timeline (`qpc_composed` plus whole periods),
the wait rounded up to whole milliseconds: truncated, a call in the last millisecond before the refresh returned at once,
and a caller flushing in a loop spun without its frames advancing (busy: 0 of 120 calls saw a new frame). Measured
(`dwm-flush-clock.sh`, Wayland and X11): busy median 16.2 ms, frames advanced on 26 of 120 calls; idle median 17.1 ms
(was 32.3 ms). Without the frame event (its open failed while the clock page opened) the wait returned at once and spun;
DwmFlush then sleeps to the refresh (branch `claude/dwmflush-review` 951b78a8).

## win32u: the default maximized size is the primary monitor's in the desktop's process too (2026-12-03)

`dlls/win32u/window.c` `get_min_max_info` (Wine `claude/maxsize-primary` 230a8b54, 4 lines). The default
`ptMaxSize` sent with `WM_GETMINMAXINFO` was the parent's client area, then adapted to the window's own monitor only if
it still equalled the primary monitor's size. In every other process the desktop window is the primary monitor's
rectangle, but in the desktop's own process (explorer, which in WineExplorer also owns the shell's windows and the
hosted native frames) it is a real window spanning the virtual screen, so those windows maximized across all monitors
(a hosted foot on two 1280x800 outputs: (-4,-4)-(2564,804)). The default is now the primary monitor's rectangle when the
parent is the desktop, as Windows documents for `ptMaxSize`. Test: `wayland-placement-cases.sh CASE=max OUTPUTS=2
SYSCMD=1`, the hosted foot maximizes to (-4,-4)-(1284,774); with the scale choice above 3 of 3 runs pass (was 0 of 10).

## wexcomp (SceneFX): the optimized blur is redrawn for every output (2026-12-03)

wexcomp `subprojects/scenefx` (`include/scenefx/types/wlr_scene.h`, `types/scene/wlr_scene.c`) and
`src/protocols/wex-window.c` (branch `claude/wexcomp-mica-dirty` d9991150). SceneFX's optimized blur node keeps one
`dirty` flag for a cache that is per output: the first output to draw it cleared the flag, and every other output had
no cached blur and fell back to live blur ("Failed to use optimized blur"); SceneFX 0.5 upstream still has the single
flag. The node now records which outputs have drawn it (`drawn_outputs`, a bit per output index) and is clean only once
every output its box intersects has; `wlr_scene_optimized_blur_mark_dirty` clears the bits. wexcomp also marks the Mica
node dirty right after creating it (SceneFX creates it clean, so nothing was ever cached until the wallpaper changed).
The corner antialiasing check in `tests/wex/verify.py` accepts the band one pixel off (half-pixel centres differ between
llvmpipe and the VMSVGA GPU, branch commit 5c8d2e18). Review fixes: the Mica node follows an output layout change (its
box, and drawn again everywhere, since an added output may reuse the index of one that had drawn it; a992aa99); a passing
corner check prints no FAIL lines (12035fff); the handles test creates its screenshot directory (b1ca06f9).

## win32u, opengl32, winewayland.drv: WGL_WINE_layer, DComp layers as compositor subsurfaces (G2, 2026-12-04)

`dlls/opengl32/winegl.xml` (and the files `make_opengl` generates from it: `thunks.c`, `thunks.h`, `unix_thunks.c`,
`unixlib.h`, `include/wine/wgl.h`), `make_opengl` (one hand-written thunk), `wgl.c`, `include/wine/opengl_driver.h`,
`dlls/win32u/opengl.c`, `window.c`, `win32u_private.h`, `dlls/winewayland.drv/wayland_layer.c` (new), `opengl.c`,
`wayland.c`, `wayland_surface.c`, `window.c`, `waylanddrv.h`, `Makefile.in`, `linux-dmabuf-v1.xml` (new),
`presentation-time.xml` (new), `wex-window-v1.xml` (synced to wexcomp's manager v18), `dlls/opengl32/tests/opengl.c`
(Wine `claude/g2-layer-surfaces` b1a5122f..56e3fde6, merged in c14f732f; design `WAYLAND_DCOMP_LAYERS.md`, G2).

A private WGL extension, `WGL_WINE_layer`, like Wine's own `WGL_WINE_query_renderer`, for wined3d's DirectComposition
route (G3). It can:

- create a layer for a window;
- export a swapchain's back buffers once as dmabufs (`EGL_MESA_image_dma_buf_export`);
- set a layer's state as one attribute list: position and size, source crop, opacity, corner radius and mask, scaling
  filter, z order;
- show a buffer;
- commit all layers of a window at once, as DComp's Commit does;
- report the buffer last presented on screen, and which buffers the compositor has released.

win32u converts positions from the window's client coordinates to raw physical ones, as it does for client surfaces.
It checks buffer counts, buffer sizes and coordinate ranges before use. It advertises the extension only when the
driver has layers and EGL can export.

On Wayland, each layer is a synchronized `wl_subsurface` of the window surface with an empty input region,
`wp_viewport` and `wp_alpha_modifier_v1`, and with wexcomp's role-less `wex_surface_effects_v1`.
`wex_surface_effects_v1` needs manager version 17. The driver binds the manager a second time at 17 for it and keeps
its own binding at 11, because managers bound at 14 and later receive a per-frame event.

Buffers are imported with `zwp_linux_dmabuf_v1` version 3, checked against its modifier list, and created
asynchronously. A refused buffer makes the call fail (the caller falls back, logged once) instead of a protocol
error. A commit applies every layer's state and then commits the window surface. `wp_presentation` feedback reports
the presented buffer, and `wl_buffer.release` the released ones. Destroying a target window unmaps its layers.

Nothing calls the extension until G3, so default behaviour is unchanged. X11 and other drivers do not offer it.
Test: `opengl32:opengl` `test_wine_layer`, skipped without the extension, without dmabuf export or import, or (for
the presentation part) without `wp_presentation`. Passes on the WineExplorer-FX VM (Mesa svga, wexcomp 3258e502),
64- and 32-bit.

The same merge set parenthesizes `(!dpi_from) != to_raw` in `win32u/window.c` `map_dpi_winpos` (branch
`claude/dpi-nits` 9c4d0bf8; no behaviour change, silences `-Wlogical-not-parentheses`).

Opaque layers (Wine `claude/g2-opaque-layers` 158bf36b, acd9e4b1, merged in 2e213be3): `WGL_LAYER_OPAQUE_WINE` (0
or 1) marks a layer's buffers as having no alpha, for `DXGI_ALPHA_MODE_IGNORE`; the next `wglSetLayerBuffersWINE`
takes it. On Wayland the same dmabufs are imported with the X variant of the exported format (AB24 as XB24, AR24 as
XR24). A compositor that does not list that variant refuses the import, and the call fails as before, so the caller
falls back. While a layer is fully opaque and not rounded, its surface gets an opaque region. Test: `test_wine_layer`
skips the opaque part when the variant is not listed and the compositor is not wexcomp.

Without the X variant (Mesa svga's AB24 has no XB24 in wexcomp's table), an opaque set on wexcomp keeps its own format
and is made opaque by the layer's opaque region, which wexcomp's scene draws without blending (SceneFX
`scene_entry_render`, blend mode none under the opaque region). Such a set has no opacity or corners in
`WGL_LAYER_EFFECTS_WINE`, and wined3d reads the effects after setting the buffers, so scenes that need them are composed
(Wine `claude/g2-opaque-fallback` 4e449f3a..ac2b8fa5, merged in 9bda22f9; BGFX-9). This relies on wexcomp's scene
behaviour, not on the protocol; the `--ignore` alpha probe guards it. Test: the FX VM, 64- and 32-bit, layer test 58
of 58 with the opaque part; `--ignore` probe with the switch on: 157 layer commits, screen pixel-identical to the
switch-off route.

## wined3d: DirectComposition scenes as compositor layers (G3, 2026-12-04, experimental)

`dlls/wined3d/swapchain.c`, `wined3d_private.h`, `adapter_gl.c`, `wined3d_gl.h` (Wine `claude/g3-layer-routing`
31e8d927..db22a01e, merged in 4478f7a3; design `WAYLAND_DCOMP_LAYERS.md`, G3).

With `WINE_EXPERIMENTAL=dcomplayers` and the private `WGL_WINE_layer` extension (G2), a DComp target scene the
compositor can express is no longer composed by wined3d. Each producer swapchain's back buffers are exported once as
a compositor layer of the target window. Every Present shows the buffer just drawn and rotates (flip model, no
readback, blit or `wglSwapBuffers`), and waits at most 100 ms for the compositor to release the next buffer. The
scene's geometry, clip, opacity, rounded corners, filter and z order go to the layers, committed at once on the
target's DC. A target without a redirection bitmap keeps its window surface cleared under the layers (on entering the
route, after a client-size change, and at a repaint that left pixels in it).

The rule: offsets and positive scales only, no soft borders, swapchain content only (BGRA/RGBA UNORM, 2-8 buffers, no
MSAA; `DXGI_ALPHA_MODE_IGNORE` producers become opaque layers, Wine `claude/g3-opaque-layers` 4ecfd8cb, merged in
2e213be3), rounded clips only as the leaf's whole destination with one circular radius, group
opacity only over one layer, and a topmost target or one without a redirection bitmap (not a glass sheet without
DwmAlpha, whose region is cut from composed pixels). Anything else, and any failure (no extension, export or import
refused, an effect the compositor lacks), keeps the existing routes; export or import failures for the producer's
life. Each fallback reason is traced once per swapchain (`+dcomplayers`). Off by default; with the switch off the
behaviour is unchanged.

Test: `scripts/dwm-dcomp-alpha-visual-probe.cpp` on the WineExplorer-FX VM (Mesa svga, wexcomp 3258e502, DwmAlpha=1),
64- and 32-bit: with the switch every Present is a layer commit and the screen is pixel-identical to the switch-off
route, also with `--ignore` (an IGNORE swap chain, an opaque layer since BGFX-9).

## wined3d, dxgi: a composition surface as a compositor layer (G4B/E slice 1, 2026-12-13, experimental)

`dlls/wined3d/swapchain.c`, `wined3d_private.h`, `wined3d.spec`, `include/wine/wined3d.h`, `dlls/dxgi/swapchain.c`
(Wine `claude/g4b-slice1` 2e36edad, from `claude/g4b-surface-layer`; design `DCOMP_SURFACE_FRAMES.md`, E).

Behind `WINE_EXPERIMENTAL=dcomplayers` (off by default; with it off nothing changes): the two snapshot frames of a
composition surface become a pair (`wined3d_dcomp_frame_pair`, called by dxgi), and the pair is one compositor layer
whose two buffers are the frame textures. A scene with one such surface (and swap chains) is shown as layers; any
other scene keeps the CPU route, `+dcomplayers` names why ("more than one composition surface", "a retained frame that
is not one of a pair"). Before a frame is refilled, wined3d asks the compositor whether its buffer was released
(`WGL_LAYER_RELEASED_BUFFERS_WINE`); if not, the frame is not reused, the pair breaks and the scene composes on the
CPU until a new pair exists: nothing waits in Commit. Releasing either frame unpairs both; the layer is destroyed on
the command stream after the presents that show it. Three counters were appended to the dcomp stats
(`layer_scenes`, `layers_shown`, `surface_layers_shown`); the first 96 bytes are unchanged for old callers.

Test: dcomp `test_surface_layer`, and `scripts/check-wayland-dcomp-layers.sh` (the colours of the compositor's own
output, tolerance 0, WineExplorer-B136 VM, both widths pending).

## wined3d, dxgi: a held layer buffer is never refilled (BINT-17, 2026-12-14, experimental)

`dlls/wined3d/swapchain.c`, `wined3d_private.h`, `include/wine/wined3d.h`, `dlls/dcomp/tests/dcomp.c`
(Wine `claude/bint17-held-buffer` 3dd2fb44902, on `claude/g4b-slice2-squashed`).

Behind `WINE_EXPERIMENTAL=dcomplayers`; with it off nothing changes (the new code is reached only from the layer route
and from a composed frame of a swap chain that has a layer). The swap chain layer route no longer waits up to 100 ms
and then draws into a buffer the compositor still holds: after the wait (now at most 20 ms) another released buffer of
the ring takes the application's next place; if none is free the application gets a spare texture that is not shown,
that frame is composed, and the held buffer goes back into the ring when released. The layer export keeps its buffer
set while the spare's names are in the ring. Three counters (`layer_buffer_swaps`, `layer_buffers_held`,
`layer_buffers_forced`) were appended after the existing ones; the first 96 bytes are unchanged. Test-only variables
`WINED3D_DCOMP_TEST_HOLD=all|next` and `WINED3D_DCOMP_TEST_HOLD_MS` simulate a compositor that holds buffers (read only
on the layer route, with the flag on; never set outside the dcomp test).

Test: dcomp `test_swapchain_layer_held_buffers`; `scripts/check-wayland-dcomp-layers.sh` on the B136 VM, both widths.

## winewayland.drv, win32u: a swap interval never blocks SwapBuffers; 8-bit pixel formats first (2026-12-04)

`dlls/winewayland.drv/opengl.c`, `dlls/win32u/opengl.c` (Wine `claude/bgfx3-wl-swap` 254b93bd, 6ab6d9a7, merged in
de411c4d; BGFX-3). With a swap interval, EGL's Wayland swap waits for the previous frame's `wl_surface.frame` callback
with no bound. The compositor sends none for a surface it does not show (hidden, occluded, a render surface without a
parent), so `wglSwapBuffers` never returned; on Windows it always returns. The driver now sets EGL's interval to 0
whenever a surface becomes current and paces the swap itself: it requests the frame callback on its own queue before
`eglSwapBuffers` commits, and at the next swap waits for it for at most the interval times the slowest output's refresh
period (17 ms without a mode). A visible window still runs at the refresh rate (62.9 swaps/s at interval 1; hidden
60.5/s on the time bound). win32u lists deep colour EGL configs (more than 8 bits a channel) after the 8-bit ones, as
Windows drivers do, so `ChoosePixelFormat` for 32-bit RGBA no longer returns RGB10A2 on Mesa/Wayland. Test:
`opengl32:opengl` on headless wexcomp pixman, 64- and 32-bit, without `vblank_mode`: no hang, 3 and 4 failures (10
before); Xvfb unchanged (0 failures); the FX VM unchanged (BGFX-5, BGFX-6).

## win32u: a new window surface starts black; opengl32 tests skip GL 4.3 queries (2026-12-04)

`dlls/win32u/opengl.c`, `include/wine/opengl_driver.h` (Wine `claude/bgfx7-clear-surface` 517fda2f, merged in
9ce161a5; BGFX-7). A new window surface reads back black on Windows. EGL leaves its first back buffer undefined, and
Mesa llvmpipe on Wayland returned garbage for an XRGB8888 surface, which single-buffered windows (front buffer mapped
to the back buffer) read before drawing (`opengl32:opengl` 5528). The first time a client context makes a window
drawable current, win32u clears its colour buffer once, from the internal context, so the client's GL state is
untouched. The framebuffer emulation and drawables without an EGL surface are skipped. `struct opengl_drawable` gains
`cleared`, and `WINE_OPENGL_DRIVER_VERSION` goes to 42.

`dlls/opengl32/tests/opengl.c` (Wine `claude/bgfx6-fbo-params-skip` 5c851bd0..; BGFX-6): `test_framebuffer` skips
without `glGetFramebufferParameteriv` (GL 4.3) and the named variants, and the other-process window tests check for it
before calling it. On a GL 4.1 driver (Mesa svga) the test called NULL and the run ended after the sync tests.

Tests: `opengl32:opengl` on Xvfb 9562, 0 failures; headless wexcomp pixman 9365, 3 failures, 64- and 32-bit; the
WineExplorer-FX VM runs the whole file (8669 and 8663 tests; the failures are BGFX-5's).


## winewayland.drv: a former subsurface gets a foreign render parent through a holder (2026-12-04)

`dlls/winewayland.drv/wayland_surface.c`, `waylanddrv.h` (Wine `claude/bgfx8-render-role` df977df9, merged in 9bda22f9;
BGFX-8). A Wayland role is permanent. A client surface that was a `wl_subsurface` (its window was in-process) and then
got a parent in another process asked for the `wex_render_surface_v1` role as well: a protocol error that cut the
process off the compositor, as when a plugin host reparents a GL/Vulkan window into another process. EGL and Vulkan
keep the surface, so it cannot be replaced. The render role now goes to a transparent 1x1 holder surface, and the
client surface becomes the holder's desynchronized subsurface at its origin. Surfaces that were never subsurfaces take
the render role themselves as before, and no surface requests a second role. Tests: `opengl32:opengl` on headless
wexcomp pixman, 64- and 32-bit: no protocol error, `test_other_process_parent` completes, 2 failures each (2753); Xvfb 0
failures; the FX VM only BGFX-5's failures, no role error.

## winewayland.drv: pbuffers render to the back buffer (2026-12-05)

`dlls/winewayland.drv/opengl.c` (Wine `claude/bgfx5-pbuffer-front` ca2accdb, development fast-forwarded; BGFX-5).
Wayland has no pbuffers, so a pbuffer (also the GL surface of a memory DC) is a hidden window surface. It kept the
default buffer mapping and drew to `GL_FRONT`, which Mesa's hardware Wayland path keeps per context: win32u copies a
memory DC's bitmap in and out with an internal context, so GL drawing into a DIB or DDB never reached the bitmap.
Pbuffers now map the front buffer to the back buffer, as winewayland's window drawables already do. Tests:
`opengl32:opengl` on Xvfb 0 failures; headless wexcomp pixman 0 (was 2, `2753`); WineExplorer-FX VM (Mesa svga) 13 and
12 failures, was 51 and 50 (64- and 32-bit), the rest BGFX-10 to BGFX-12.

## B239, B240: the session mapping is read-only for clients; remote memory query rights as on Windows (2026-12-01)

Wine `claude/b239-b240` (e85f5dd0 B239, c8941bb6 B240, on batch 1171's 02a65bd0), two commits.
Measured on the Windows 11 host (build 26300, unelevated, 64-bit and 32-bit under WoW64, own black-box probe;
measurements in the side-session notes `b239-b240-measurements.md`):

- **B239** (`server: Make the session mapping read-only for clients, through the Windows API and natively.`,
  `server/directory.c`, `server/mapping.c`): the session mapping (`\KernelObjects\__wine_session`), which holds the
  window, class, desktop, queue and object state that the server writes and every process reads, was writable by any
  client two ways. It had no security descriptor, so `SECTION_MAP_WRITE` or `SECTION_EXTEND_SIZE` opened; and its
  backing was a read-write file that `mapping_get_fd` hands to every client, so a client could write or resize it
  natively (`pwrite`, a writable shared `mmap`, `ftruncate`, a reopen through `/proc/self/fd`).
  - The descriptor: owner SYSTEM, `SECTION_MAP_READ | READ_CONTROL` for Everyone and an OWNER RIGHTS entry with the
    same rights, so the owner gets no implicit `WRITE_DAC` either (B183's `make_proxy_sd`). That is what Windows
    grants an unelevated client on its own equivalent, the win32k shared section (`\Windows\SharedSection`,
    `\Sessions\<n>\Windows\SharedSection`): maximum allowed 0x20004; write, extend, execute, query, `WRITE_DAC` and
    `WRITE_OWNER` refused. It is created at startup with no current thread, so `create_session_mapping` applies the
    descriptor through `set_sd_defaults_from_token` without a token (`default_set_sd` would dereference `current`).
    Not measured: an elevated Windows client (Windows' owner is Administrators; Wine's is SYSTEM behind OWNER RIGHTS).
  - The backing: a memfd (`wine-session`, mode 0600) of a fixed reserve, 256 MB on a 64-bit server and 64 MB on a
    32-bit one, sparse, so pages cost nothing until used. The server maps all of it writable for itself, closes its
    writable descriptor and seals the memfd `F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_FUTURE_WRITE | F_SEAL_SEAL`. The
    section object, and so every client, gets only an `O_RDONLY` reopen (`/proc/self/fd`). The session grows by
    handing out further blocks of the reserve and raising the section's size; the file never changes size and no
    seal is ever loosened. One memfd rather than one per block keeps win32u's offset-based mapping of one section
    unchanged. Without sealed memfds or `/proc` the server warns and keeps the growable temporary file of before.
  - Behaviour change: growth past the reserve now fails with `STATUS_NO_MEMORY` (new windows, classes and other
    shared objects fail) where it used to be unbounded; the server warns once on stderr at 75% of the reserve.
    Headroom, measured: an idle Wine session uses 1.34 MB; the 3000-window test (64 classes) adds about 560 bytes a window (an upper bound: growth comes in 1.5x steps), 3.0 MB in all, and a second run to 6,500 windows 4.5 MB; the Windows 11 host desktop (Electron apps, Explorer; no Office open, unmeasured) has 1,144 windows, 158 classes and 181 GUI threads, about 2 MB in Wine terms. The 256 MB reserve is about 55 times the heaviest run and 120 times that desktop, the 64 MB one about 14 times the heaviest run; the warning comes at 192 or 48 MB.
  - Not changed here: `__wine_user_shared_data`, also created without a descriptor (done in B244, below).
- **B240** (`server: Require only the limited query right ...`, `server/mapping.c`): Wine was stricter than Windows.
  Reported first as the opposite, `APC_VIRTUAL_QUERY` accepting `PROCESS_QUERY_LIMITED_INFORMATION` where
  `VirtualQueryEx` is documented to need `PROCESS_QUERY_INFORMATION`; measured wrong: Windows 11 serves
  `NtQueryVirtualMemory` on another process with the limited right alone for MemoryBasicInformation,
  MemoryMappedFilenameInformation, MemoryImageInformation and MemoryRegionInformation (only
  MemoryWorkingSetExInformation needs `PROCESS_QUERY_INFORMATION`; Wine does not implement it for other processes).
  So `APC_VIRTUAL_QUERY` stays, with a comment, and the mapped file name (`get_mapping_filename`) and image
  information (`get_image_view_info`), which asked for `PROCESS_QUERY_INFORMATION`, now need the limited right.
  Audited and unchanged, as on Windows: `PROCESS_VM_OPERATION` for allocate, free, protect, flush, lock, unlock, map
  and unmap (it alone suffices; every other right without it is refused); `PROCESS_CREATE_THREAD` for
  `NtCreateThreadEx`, plus the limited query right for a WoW64 caller (Wine's WoW64 layer queries
  `ProcessWow64Information` first, as Windows' does); `PROCESS_DUP_HANDLE` for duplicating out of another process.
  Seen and not acted on: Windows' `CreateRemoteThread` created the thread in the target even through a handle without
  `PROCESS_CREATE_THREAD`.

Tests: ntdll:om `test_shared_session_section` (Wine's mapping and Windows' SharedSection, whichever exists: the
API refusals and the refused writable view) and `test_shared_session_growth` (at least 3000 windows of 64 classes,
more while the server still reuses freed objects, force growth; the new blocks' windows and classes work);
kernel32:virtual `test_remote_access_rights` (each operation one right short, and with its right alone); the native
checker `scripts/lab/b239-session-backing.c` against a running Wine process and its wineserver (the client's view not
writable, its descriptors `O_RDONLY`; `pwrite`, writable shared `mmap`, `ftruncate` grow and shrink refused on the
client's own descriptor and on `/proc/<pid>/fd` and `map_files` reopens; no writable descriptor in the server).

Results, assembled WoW64 build on wexgpo2 under Xvfb against the 02a65bd0 base: ntdll:om and kernel32:virtual 0
failures at 64 and 32 bits (base 0 and 0); user32:win 2 and user32:msg 188 failures at each width on base and branch
alike, the same lines; the native check passes (seals 0x37; read-write reopens through `map_files` refused with
EPERM; the client caches no descriptor; the server's only descriptor is read-only). On Windows 11 (64/32) the new
checks pass; the files keep the base's existing Windows failures (kernel32:virtual 378 at 64 bits, ntdll:om 2 at 32
bits, `NtCreateKey` access).

## advapi32: GetCurrentHwProfile reads the hardware profile (2026-12-05)

`dlls/advapi32/advapi.c`, `dlls/advapi32/tests/hwprofile.c`, `programs/wineboot/wineboot.c` (Wine
`claude/b237-hwprofile-1173` 91d03b9a; B237). Stock Wine's `GetCurrentHwProfileW` is a stub and the A function returns a
fixed GUID. Both now read `HKLM\System\CurrentControlSet\Control\IDConfigDB` as Windows does and create the profile's
GUID and "Undocked Profile" name when missing; wineboot creates them at machine setup, since a standard user cannot
write HKLM. Tests: `advapi32:hwprofile`, 23 tests on Windows 11 and Wine, 64- and 32-bit.

## ntdll tests: more NtQueryLicenseValue cases (2026-12-05)

`dlls/ntdll/tests/reg.c` (Wine `claude/licensevalue-tests-1173` 5a99c0ff, written by Qwen). Tests only: NULL and empty
names, NULL result length and type, buffer sizes, measured on Windows 11 (64- and 32-bit); Wine-only cases use
synthetic values under `HKLM\Software\Wine\LicenseInformation`.
## B216 step 1: WTSEnumerateSessions in session 0 lists the users' sessions (2026-11-30)

- `server/protocol.def`, `server/session0.c`: `get_session0_sessions` gives a program of session 0 the users' sessions
  linked to it (session id, the account's uid, the Unix pid of the session's server) and their number, also with
  `STATUS_BUFFER_TOO_SMALL`, so the caller asks again with room for all; a session's program gets
  `STATUS_ACCESS_DENIED`. Server protocol 1007.
- `dlls/wtsapi32/wtsapi32.c`: `WTSEnumerateSessionsW` (and so the A version) in session 0 lists session 0 as
  "Services", disconnected, and each linked session; the one whose server runs in seat0's active login session is the
  active "Console", the others are disconnected with an empty name. Which one is active comes from logind over D-Bus,
  through WineExplorer's `wexhost.dll` (`WexConsoleSession`, loaded at run time as msi, shell32 and wbemprox load it):
  the user's server is started inside the user's login session, so `GetSessionByPID` of the server names it, compared
  with seat0's `ActiveSession`; a server with no login session (started from a systemd user unit, say) is matched by
  the active session's account instead, only when exactly one linked session has that account. If session 0's
  request fails, `WTSEnumerateSessionsW` there fails with its error, never the stock one-session list. Office
  Click-to-Run's service looks there for the logged-on user (B216).
  `WTSGetActiveConsoleSessionId` is unchanged: no traced program calls it from session 0 yet.

Why upstream Wine does not need it: one session, no session 0 apart from the user.

Test: suite section `s0_wts` (session 0 lists itself as "Services" and the linked standard user's and
administrator's sessions, disconnected since the suite has no seat0 session; two sessions outgrow the first reply,
so the retry is what lists them; a session's program keeps the stock list); the active "Console"
on an installed image, in the C2R lab (`c2r-o24`, docs/LABS.md).

## B216 step 2: a service in session 0 starts a process in a linked session (2026-11-30)

Design: docs/SESSION0_USER_LAUNCH.md (draft 2, the review's A1, C1 to C4, the implementation notes). Server protocol
1010, session link version 15 (rebased onto development 19b3dba3, Wine `claude/b216-step2-1174`). Stock files touched:

- `dlls/wtsapi32/wtsapi32.c`: `WTSQueryUserToken` in session 0 asks the server (`get_session_user_token`): a caller
  holding SeTcbPrivilege gets the linked user's limited token; 1314 without it, 1008 for a session without a link.
- `server/token.c`, `server/security.h`: `token_create_session_user` (the token from session 0's own account records
  only, cut as UAC's filtered token, bound to the session's link, marked `session_launch`), `token_launch_session`,
  `token_holds_privilege` (held, enabled or not: used only on this path, C4).
- `server/session0.c`: `get_session_user_token`.
- `server/process.c`: `new_process` in session 0 with a `session_launch` token starts the launch instead of a
  process (`x_launch_start`, STATUS_PENDING and the launch's handle); in a user's server, `wex_launch &
  WEX_LAUNCH_SESSION_CHILD` (the registered launcher only, for a launch it took) answers the child's Unix
  environment in the new reply field `wex_env` (the user server's prefix and an allowlist of its own variables);
  `session_logon_token` (the session's first program's token, factored out of `create_process`; also what a launch
  gets, C3); `end_launch_process`; `assign_job` refuses a stand-in (5); `get_process_from_handle` answers a launch's
  stand-in with STATUS_ACCESS_DENIED (X3's other stand-ins keep STATUS_NOT_SUPPORTED).
- `server/thread.c`: `resume_thread` on a launch's thread stand-in sends its one resume; a further one gives 5.
- `server/protocol.def`: `new_process` gains `wex_launch`, `wex_launch_id`, `wex_file_id`, `wex_file_size` and the
  reply's `wex_env`; new requests `get_session_user_token`, `x_launch_result`, `register_session_launcher`,
  `get_session_launch` (its reply: the launch, then the user's name and the user server's prefix),
  `set_session_launch_result`.
- `include/wine/wex_session0.h`: `WEX_X_LAUNCH` (16), `WEX_X_LAUNCH_CTL` (17), `struct wex_x_launch_req`,
  `wex_x_launch_reply`, `wex_x_launch_ctl`, `WEX_LAUNCH_*`, `WEX_PS_ATTRIBUTE_LAUNCH_ID`, `WEX_PCALL_LAUNCH`.
- `server/session0_x.c`, `session0_x.h`: LAUNCH and LAUNCH_CTL dispatch, a LAUNCH frame carries its caller's
  description size, `x_peer_reply`, `x_issue_process_ref`; the peer's end ends its launches that never ran.
- `server/session0_xproc.c`: session 0's side (the launch, its caps, X3's process stand-in, the thread stand-in, A1,
  `x_launch_result`); `server/session0_xlaunch.c` (new): the user server's queue, C1's registration, C2's time-out
  (1053), the session child's environment.
- `dlls/ntdll/unix/process.c`: `NtCreateUserProcess` waits for a launch (STATUS_PENDING) and takes its handles;
  sends the image's file index and size; with `WEX_PS_ATTRIBUTE_LAUNCH_ID` asks for the session child's view and
  builds the child's Unix environment from the server's reply (`build_session_envp`: of its own only Wine's loader
  variables pass).
- `programs/services/launch.c` (new), `services.c`, `services.h`, `Makefile.in`: the session's service manager
  collects launches: the image only from the shared machine trees and the file session 0 named, the user's own logon
  token, the user's environment (CreateEnvironmentBlock, then the profile variables from the user's name; a
  service's `lpEnvironment` is ignored), the working directory in the user's view, `NtCreateUserProcess` suspended.
- The audit's Event Log side (R4, A2): `server/session0_xproc.c` keeps each launch's outcome in a ring of numbered
  records (`launch_audit_*`, at most 64) and answers the new request `get_session_launch_audit` (the first record
  numbered above the reader's cursor, never removed; SYSTEM with SeTcbPrivilege in session 0 only);
  `dlls/wevtsvc/launchaudit.c` (new) reads it from the service's loop in session 0 with its own cursor and stores
  9100/9101 in the System log, 9102 for a gap; `wevtsvc.c` calls it, `wevtsvc_private.h`, `Makefile.in`.
- `dlls/wevtsvc/wevtsvc_msg.mc`: messages 9100 (`WEX_MSG_SESSION_LAUNCH`), 9101
  (`WEX_MSG_SESSION_LAUNCH_REFUSED`) and 9102 (`WEX_MSG_SESSION_LAUNCH_LOST`) of our own source "WineExplorer Session 0"; `loader/wine.inf.in` registers the
  source under `Eventlog\System` (EventMessageFile wevtsvc.dll, TypesSupported 7).
- The review's R1 to R5 (SESSION0_USER_LAUNCH.md, "The implementation's review"): `new_process` refuses standard
  handles (STATUS_NOT_SUPPORTED) and modified launch tokens (`token_launch_unchanged`, fields `launch_luid` and
  `launch_changed` in `struct token`); `new_process` gains `wex_file_dev`; the child's environment fails instead of
  truncating and is built before `fork` (`build_session_envp`); the launch entry records its process
  (`x_launch_child_created`); the prefix comes from the server's config directory.

Why upstream Wine does not need it: one server per prefix and no session 0.

Test: suite sections `s0_wts` (the token rows) and `s0_userlaunch` (identity, groups and environment equal the
user's own, the session's Unix environment, the profile in the child's view, wait and exit code, TerminateProcess 5,
the one resume, A1, an image outside the shared trees 2, the working directory, 1314, 1450, the audit lines, the
Event Log's 9100 and 9101 entries, N3's token copy staying in session 0).

## B241: session 0's Unix programs come in through launch capabilities (2026-12-05)

Design: docs/SESSION0_LAUNCH_CAPABILITY.md. Server protocol 1012, session link version 16 (on B216 step 2, Wine
`claude/b241-s0-launch-cap-1174`). A program that connects to session 0's master socket on its own is refused instead
of becoming LocalSystem. Stock files touched:

- `server/process.c`: `create_process` refuses a parentless connection in session 0 (logged, STATUS_ACCESS_DENIED)
  unless it comes with `WEX_CREATE_LAUNCH_CAP` and a token (development mode, `WEX_SESSION0_DEV=1`, still admits it
  as LocalSystem, logged); `process_join_job`; a job's `terminated` flag and `process_job_ended`, so that an
  admission never joins a terminated job. `server/session0_launchcap.c` keeps the admission's pidfd as the
  process's `wex_pin_pidfd`.
- `server/session0_launchcap.c` (new), `server/Makefile.in`: the capability object (a SEQPACKET socket pair with
  SO_PASSCRED and SO_PASSPIDFD, bound to a copy of the issuer's token, its job and its session), the admission
  (SCM_RIGHTS, SCM_CREDENTIALS and SCM_PIDFD checked; a new process with its own token copy per connection), the
  request `get_launch_capability` (session 0 only; none for protected processes or registry clients) and
  `launch_cap_for_root`.
- `server/session0.c`, `session0.h`, `include/wine/wex_session0.h`: root's links are accepted untrusted, for
  `WEX_SESSION0_ROOT_LAUNCH` only (a one-use or `--unix` multi-use LocalSystem capability); `WEX_CREATE_LAUNCH_CAP`.
- `server/request.c`, `process.h`: `pidfd_pid` shared.
- `server/protocol.def`: the request `get_launch_capability`.
- `dlls/ntdll/unix/server.c`: with `WINE_S0_LAUNCH_FD`, `server_init_process` connects through the capability, never
  the master socket; a gone capability is fatal; the server closing the connection before the first thread's fd (a
  refusal) is a fatal error (exit 1), not the usual quiet exit 0.
- `dlls/ntdll/unix/process.c`: session 0's Unix spawns (`__wine_unix_spawnvp`, `fork_and_exec`) hand the child a
  capability of its own, except a Unix program started with a token or a parent attribute, which gets none.

WineExplorer side: `src/wex-s0-run` (new, root only, installed by `package-wine.sh` as `/usr/local/sbin/wex-s0-run`
mode 0700); every caller that ran Wine as session 0's account moved to it.

Test: suite section `s0_launchcap` (a LocalService script's wine is LocalService; unset or closed capability refused;
wex-s0-run gives SYSTEM, passes the exit status, `--unix` covers every Wine program; non-root EPERM; the root request
refused for others; a bare master socket connection refused and logged; a script started through
CreateProcessAsUser refused; a terminated job admits nothing; the domain state refresh).

## B244: the user shared data is read-only for clients (2026-12-05)

Wine `claude/b244-usd-sealed-1174` 16c640b0: `server: Make the user shared data read-only for clients, through the
Windows API and natively.` (one commit: the first version, the review's process-object sender, the
`usd_offer_sender` rule, and the version fields and handover sending found by the stacked run), on B241
(`claude/b241-s0-launch-cap-1174` 90ac4017, on development 19b3dba3). The reviewed history stays on
`claude/b244-usd-sealed` (fda1bc15, 35e05b2e, 245dad04). Protocol 1013 (B216 1010, B241 1012, in merge order). Files:
`server/mapping.c`, `server/directory.c`, `server/process.c`, `server/process.h`, `server/session0_launchcap.c`,
`server/protocol.def` (and the generated headers), `dlls/ntdll/unix/virtual.c`, `dlls/ntdll/unix/env.c`,
`programs/wineboot/wineboot.c`.

- The problem: `\KernelObjects\__wine_user_shared_data` (KUSER_SHARED_DATA, mapped at 0x7ffe0000 in every process)
  had no descriptor and a read-write backing file that every client got, and ntdll opened it with
  `SECTION_ALL_ACCESS` to write the static fields. Any process could rewrite the time, version, processor-feature,
  XState and policy fields every other process reads.
- Measured on the Windows 11 host (build 26300, unelevated, 64-bit and 32-bit, own black-box probe): there is no
  named object for it; its page is a read-only MEM_PRIVATE page that refuses VirtualProtect (error 87),
  NtProtectVirtualMemory and NtFreeVirtualMemory (`STATUS_INVALID_PAGE_PROTECTION`), NtWriteVirtualMemory
  (`STATUS_PARTIAL_COPY`), WriteProcessMemory (error 998) and NtUnmapViewOfSection (`STATUS_NOT_MAPPED_VIEW`).
- The backing and descriptor, as B239: a memfd (`wine-user-shared-data`, mode 0600, one page) that the server maps
  writable, seals `F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_FUTURE_WRITE | F_SEAL_SEAL` and reopens `O_RDONLY` for the
  section object, through a helper shared with the session mapping (`create_sealed_backing`); the descriptor owner
  SYSTEM, `SECTION_MAP_READ | READ_CONTROL` for Everyone and OWNER RIGHTS. The server keeps writing its time fields
  through its own mapping. Without sealed memfds or `/proc` it warns and keeps the old writable file.
- ntdll: opens the section with `SECTION_MAP_READ`; refuses NtProtectVirtualMemory and NtFreeVirtualMemory on the
  page with `STATUS_INVALID_PAGE_PROTECTION`, as Windows does. Without that check a process freed its own page (seen
  on the branch: the test crashed at its next tick-count read) and reprotecting failed with Wine's own
  `STATUS_ACCESS_DENIED`; on the base, by the code and not run, reprotecting writable would have succeeded on the
  read-write file and written through to every process.
- The static fields: ntdll still computes them (`virtual_init_user_shared_data`), but sends the whole structure in the
  new `set_user_shared_data` request. The server takes it once, only from its designated sender (`usd_sender` in
  `server/process.c`): the first process created without a parent, before any other client exists, held as the
  process object (ids are reused). If that process dies before sending (a first run interrupted, a first client that
  never reaches `run_wineboot`), the next parentless process becomes the sender, with one stderr line ("first process
  ... exited before setting the user shared data; ... will"), instead of every process seeing a zeroed page for the
  server's life (TickCountMultiplier 0: GetTickCount stuck at 0). In session 0 the first process is the launcher
  root's; WineExplorer's system-group clients used to skip the initialisation in `run_wineboot` and now send it.
  Another caller before that is refused with `STATUS_ACCESS_DENIED` and a line on the server's stderr; later calls
  (every parentless launch sends it) are refused silently. The data is validated (tick multiplier, large page size,
  processor and group counts, version, architecture, feature flags 0 or 1, XState sizes) and a malformed structure
  is refused with `STATUS_INVALID_PARAMETER` and a stderr line; only the static ranges are copied, the server's time
  fields untouched.
- Who may become the sender (`usd_offer_sender`, the Session 0 reviewer's C1): a plain parentless process, or in
  session 0 a program admitted through root's launch capability (LocalSystem through `wex-s0-run`, issuer 0). Never
  a registry channel of a user's program (a parentless process of session 0 with that user's token) and never a
  program admitted through a process's launch capability (the issuer's token, possibly LocalService): otherwise,
  once session 0's first process had died before sending, a lower-privileged program could set the fields every
  process reads. `create_process` offers neither kind; `session0_launchcap.c` offers root's admissions.
- Every parentless process sends the static fields in `run_wineboot`, also one that finds the wineboot event made
  already: before, only the process that started wineboot sent them, so after a handover in a running session 0 the
  new sender never sent and the page stayed zeroed (found by the `s0_launchcap` rows).
- The version fields (stacked run, batch 1174): wineboot's `create_user_shared_data` wrote NtBuildNumber,
  NtProductType, ProductTypeIsValid, NtMajorVersion, NtMinorVersion, SuiteMask and NtSystemRoot into the page from
  `RtlGetVersion` (the configured Windows version); with the page read-only that open failed (`c0000022`) and the
  fields stayed 0. wineboot now sends them in `set_user_shared_data_version`, which the server takes only from a
  process holding a one-shot right (the Session 0 reviewer's V1-V5): `create_process` sets it on a child only when
  the sender itself creates it and asks for it with `NEW_PROCESS_WEX_USD_VERSION` in `new_process`'s flags, which its
  ntdll passes only for its `wineboot --init` (`run_wineboot`); never on an admission or a registry channel, never
  inherited, not moved at a handover, gone with the process. The first call consumes it, refused or not. The server
  validates the values (the versions Wine knows: major version 2 to 10, minor up to 99, product type 1 to 3, or 0
  before NT 5 (Win32s, Windows 9x, as stock wrote it); a bad one: `STATUS_INVALID_PARAMETER`, nothing written) and
  sets ProductTypeIsValid itself; NtSystemRoot (`C:\windows`) is the server's own, written when it makes the page and
  again after the static fields' copy, so it is set even if no version is published; a process without the right
  is refused with a stderr line ("has no right to set the user shared data's version"). If that wineboot dies first
  the fields stay 0 (fail closed); so does a session 0 whose first process died before sending, since the program
  that takes over found wineboot started and starts none. They are set once per server (`usd_version_set`, on a
  successful write): afterwards `create_process` grants no right and the request refuses one granted earlier
  (`STATUS_ACCESS_DENIED`). A version change therefore shows on the page after a server restart, as on Windows
  after a reboot (GetVersionEx and RtlGetVersion follow the registry at each process start); in stock Wine any later
  wineboot run, or any process, could rewrite them. With the system-tier launcher its wineboot-init (a system client)
  is not the sender; the user's flagged wineboot --init that follows it sets them.

Tests: kernel32:virtual `test_user_shared_data_protection` (each refusal above, with Windows' codes; the page still
read-only and unchanged afterwards); ntdll:om `test_shared_session_section` now also takes
`\KernelObjects\__wine_user_shared_data`; the native checker `scripts/lab/b239-session-backing.c` with the backing
name as its third argument; `scripts/lab/b244-usd-handover.sh` (a native connection is the server's first process
and closes before sending; the next Wine program must become the sender and see the page set); suite section
`s0_service`: `scripts/b244-usd-probe.c` (static fields set, GetTickCount advancing) at 64 and 32 bits in session 0
beside the running wuauserv and in a standard user's session, and no refused or replaced sender in session 0's log;
`s0_userlaunch` (B216): the probe launched into the user's session at 64 and 32 bits, no refused or replaced sender
in either server's log; `s0_launchcap`: a fresh session 0 (its own log, `s0_start LOG`) whose first process, a
native stand-in through root's capability (`scripts/lab/b244-s0-first.py`), exits before sending; a probe admitted
through a LocalSystem program's process capability (`b244-usd-probe.c spawn`) is refused and sees the page unset, a
user program's registry channel does not take the role, and the next `wex-s0-run` program does (one handover line,
from the stand-in to it) and sees the page set.

Results, assembled WoW64 build on wexgpo2 under Xvfb against the 84110844 base: kernel32:virtual, ntdll:time,
ntdll:info and user32:win 0 failures at 64 and 32 bits (base 0); ntdll:om the base's one line at each width (om.c:2361,
a todo that succeeds); ntdll:virtual's only failures are syscall-table lines for WineExplorer's own syscalls, which
B244 does not touch. The native check passes for both backings (`wine-session` and `wine-user-shared-data`: seals
0x37, `pwrite`, writable shared `mmap` and `ftruncate` refused with EPERM through a `map_files` reopen, no writable
descriptor in the client or the server). On Windows 11 (64/32) the new checks pass; the files keep the base's existing
Windows failures (kernel32:virtual 378 at 64 bits, ntdll:om 2 at 32 bits).

After the review (35e05b2e, wexgpo2): kernel32:virtual and ntdll:time 0 failures at 64 and 32 bits, ntdll:om the
base's line; the handover test passes (the server names the handover, both probes PASS); `WEX_SUITE_ONLY=s0_base,
s0_xproc,s0_service,s0_wts wex-run.sh normal` ALL PASS (PARTIAL; the three B244 rows pass) and `t1suite` ALL PASS. A
B216 launch (lab only: B244 merged onto X0's Wine `claude/b216-step2-1173` 1d75c4e1 as e9d79017, with WE
`claude/b216-1173` b4d5dff5's `s0_userlaunch`): the probe launched by session 0 into the user's session through
WTSQueryUserToken and CreateProcessAsUser sees the page set and ticking at 64 and 32 bits, and neither server logged
a refused or replaced sender (`WEX_SUITE_ONLY=s0_userlaunch`, 32 checks, ALL PASS). Those rows go into
`s0_userlaunch` when B216 step 2 and B244 meet in a batch.

## B238 WO-2: protected processes, server core with simulated protection (2026-12-05)

Wine `claude/b238-wo2-server-core` on development 39b0b2b0 (not yet merged). First commit, on its own (B245, every
build): `new_thread` into another process needs `PROCESS_CREATE_THREAD` on the handle unless the caller created the
process (`server/process.h`: `initial_creator`, held until the initial thread exists; `process.c`, `thread.c`).
Second commit, on its own (B247, every build): `new_thread` into a process whose last thread has exited fails with
`STATUS_PROCESS_IS_TERMINATING` (`thread.c`); it crashed the wineserver. Then WO-2 itself. New `server/protection.c`;
`server/process.c`, `process.h`, `thread.c`, `handle.c`, `debugger.c`, `device.c`, `session0_xproc.c`, `protocol.def`
(`new_process` gains `protection`; `get_process_info` and `init_first_thread` gain a reply byte: protocol 1014;
`protection` is an `unsigned short` in `new_process`'s padding, with `NEW_PROCESS_PROTECTION_*` for SAME, none and
invalid); kernelbase `process.c` (level → `PS_PROTECTION` byte, `SAME` passed to the
server, `GetProcessInformation(ProcessProtectionLevelInfo)`); ntdll `unix/process.c` (forwards the request,
`ProcessProtectionInformation`, `IsProtectedProcess`), `unix/server.c` (PEB bits); wow64 `process.c` (class 61);
`include/processthreadsapi.h` (`PROCESS_PROTECTION_LEVEL_INFORMATION`). Shipped builds still answer every protection
request with 577 (B206); only a server built with `-DWEX_B238_PP_LAB_TEST` grants a level. The rules (handle checks,
debug, jobs, the creator's rights, `resume_thread` accepting `THREAD_RESUME`, the initial thread of a protected
process created only by its creator) apply in every build and change nothing for unprotected processes. Details,
the implementation audit and results: `docs/PROTECTED_PROCESSES_WO2.md`.

## AppInfo.Current; a CoreWindow's caption is the application's display name (2026-12-05)

Wine `claude/appinfo-window-title` (34e92e28 on development 39b0b2b0), from the XAML work: under Wine the Calculator's
window was titled `CalculatorApp.exe`; Windows titles it "Calculator" (frame and CoreWindow alike), the application's
VisualElements DisplayName, not the package's Properties DisplayName ("Windows Calculator").

- `dlls/windows.applicationmodel/appinfo.c` (new), `main.c`, `classes.idl`, `private.h`, `Makefile.in`:
  `Windows.ApplicationModel.AppInfo` (statics `Current`; `IAppInfo`, `IAppInfo2`, `AppDisplayInfo`). Id and package
  family name come from the AppUserModelId, DisplayName and Description from
  `Applications/Application[@Id]/VisualElements` in the manifest, with ms-resource names resolved through the
  package's resources.pri. Without a package, as measured on Windows 11: E_POINTER for NULL, else 0x80073d57 with the
  value untouched. `GetFromAppUserModelId` and `GetLogo` are stubs.
- `dlls/windows.ui/window.c`, `private.h`: the native CoreWindow's caption is `AppInfo.Current`'s display name; the
  executable's name only without a package.
- Tests: `model.c` (unpackaged, the measured errors), `application.c` (packaged; the test manifest's VisualElements
  now differ from its Properties).

Lab (U1 guest, s1174b + this): windows.applicationmodel model 111 tests, 0 failures, x86_64 and i386; the Calculator's
window is "Calculator" (`ms-resource:AppName` resolved).

## B238 WO-3 prerequisites (2026-12-06)

Wine `claude/b238-wo3-prereq` on development 33562177 (not yet merged), each commit on its own:

- `server/thread.c`: `create_thread` also refuses an exited process (`end_time` set), next to `is_terminating`
  (B247 follow-up, every build; `new_thread` already did).
- `dlls/ntdll/unix/process.c`: `ProcessWow64Information` of another process is 0 once it has exited, as on Windows
  (every build). Test: `dlls/ntdll/tests/info.c` (`test_query_process_wow64`). Closes B247's WoW64 row.
- `server/process.c`: `new_process` decides the protection after the job breakaway refusal (only the order; a
  protection level with `CREATE_BREAKAWAY_FROM_JOB` in a job without breakaway now fails with 5, not 577).
- `server/process.c`: `process_in_job` needs `PROCESS_QUERY_LIMITED_INFORMATION`, not `PROCESS_QUERY_INFORMATION`
  (every build). Test: `dlls/kernel32/tests/process.c` (`test_IsProcessInJob`).
- `server/process.c`: B238 D2: an inherited job that would keep a protected process the creator may not assign fails
  the creation with 5 instead of being skipped (lab-only effect before WO-9).
- `server/handle.c`, `protection.c`, `process.h`: B238 D1: a duplicate of a handle to a protected process or thread
  gets what the destination may hold (`protection_duplicate_access()` in `protection.c`, called from
  `duplicate_handle()` in `handle.c` after the access is computed; lab-only effect before WO-9).
- `server/handle.c`, `handle.h`, `process.c`, `protection.c` (branch `claude/b238-wo3-inherit`): inherited handles
  get the same rule (`narrow_inherited_handles()` in `handle.c`, called by `new_process` once the new process's
  protection is set); the `protection.c` header comment says duplication and inheritance are judged for the
  destination.

## App services, phase 0: the catalog reader accepts app service and full-trust lines (2026-12-06)

Wine `claude/appsvc-catalog-reader` (43106cd6 on development 1208a993), `docs/uwp/APP_SERVICES.md` phase 0:

- `server/uwp_context.c`, `server/uwp_context.h`: a catalog record may hold `appservice` (application id, service
  name, optional entry point) and `fulltrust` (application id, relative executable path, optional
  `GroupId=Parameters`) lines; the reader checks their form and does not use them. A line whose keyword starts with
  `x-` is reserved for later additions and ignored. Any other unknown keyword still makes the record corrupt. No
  protocol change. It ships before `wexappx` writes such lines (a record the reader rejects stops every application of
  that package).
- Test: `tests/uwp/u1_0` (`context-negatives.c` takes further corrupt records; `run-wine-packaged.sh` adds the new
  lines to the registered application's record and writes nine records with a bad line each). Lab (wexgpo3, a copy of
  a WoW64 build with this server): context negatives 27 checks, all pass, x64 and x86; with the old reader the record
  with the new lines is corrupt (control: `registered_application` 0xc0000102).

## App services, phase 1: the reader's cross-checks, wexappx writes app service and full-trust lines (2026-12-06)

Wine `claude/appsvc-catalog-checks` (350810ec on phase 0's 43106cd6), `docs/uwp/APP_SERVICES.md` phase 1:

- `server/uwp_context.c`, `server/uwp_context.h`:
  - A relative path never has a DOS device name as a component (CON, PRN, AUX, NUL, COM1-9, LPT1-9, CONIN$, CONOUT$,
    with or without an extension).
  - A record whose lines disagree is corrupt: duplicate application ids or service names (ignoring case),
    appservice/fulltrust lines for an application without an app line, one application's full-trust lines naming
    two executables, two default groups or a duplicate group id, or more than 100 applications, 256 app services or
    256 full-trust lines.
  - No protocol change.
- WineExplorer `src/programs/wexappx/wexappx.c`:
  - Reads the `windows.appService` extensions (Name, EntryPoint) and the `windows.fullTrustProcess` extensions
    (Executable, ParameterGroup) of each application, and writes `appservice` and `fulltrust` lines (a line without a
    group, then one per group).
  - Refuses at install what the reader would refuse, plus an extension outside an application, an executable missing
    from the archive, and application ids that differ only in case (Windows' registration refuses them,
    0x80073CF6).
- Tests: `tests/uwp/u1_0`:
  - `context-negatives.c` checks a control record (0xc0000034) before the corrupt ones.
  - `run-wine-packaged.sh` writes 25 bad records: path negatives, DOS device names and the cross-checks.
  - `test-wexappx.sh` installs a package with app services and full-trust groups, checks the record lines and that
    it launches like the plain package, and refuses 14 bad manifests (review F1: Parameters or Executable too long).
- Lab (wexgpo3, WoW64 build):
  - Context negatives: 44 checks, all pass, x64 and x86.
  - test-wexappx: 75 checks, all pass, with the 64-bit and the 32-bit wexappx.exe.
  - Control with the phase 0 reader: exactly the 13 new records (device names and cross-checks) are accepted
    (0xc0000034), x64 and x86.

## B252, B253: named and anonymous pipes as on Windows (2026-12-06)

Wine `claude/b252-first-pipe-instance` (on development e38d1f91), a behaviour change for every Wine program:

- `dlls/kernelbase/sync.c` (`CreateNamedPipeW`): B252: `FILE_FLAG_FIRST_PIPE_INSTANCE` passes `FILE_CREATE`
  instead of `FILE_OPEN_IF`, which the server already refused with `STATUS_ACCESS_DENIED` for a pipe that has an
  instance: `ERROR_ACCESS_DENIED`, as on Windows. Before, the flag did nothing, and a second server joined a name it
  did not make and took some of its callers (tokenbroker, wevtsvc, rpcrt4's first listening pipe, the app service
  broker rely on it). Test: `dlls/kernel32/tests/pipe.c` (refused for an existing name, the caller's own instance
  too; a new name made with it, then a plain instance joins).
- `dlls/kernelbase/sync.c` (`CreatePipe`): B253: B165's default DACL for an anonymous pipe has its generic rights
  mapped with the file mapping, as Windows does when it applies a default DACL (measured on Windows 11: `GA` becomes
  `FILE_ALL_ACCESS`, `GR|GX` 0x1200a9). B165's check in `dlls/kernel32/tests/pipe.c` failed on Windows; it now
  compares with the mapped default DACL and passes on Windows 11 x64 and x86.

## B257: a primary token is not a thread's token (2026-12-06)

Wine `claude/b257-primary-thread-token` f60f62e0 (on development e38d1f91):

- `server/token.c` (`security_set_thread_token`): a primary token given as a thread's impersonation token
  (`SetThreadToken`, `NtSetInformationThread(ThreadImpersonationToken)`) is refused with `STATUS_BAD_TOKEN_TYPE`,
  as measured on Windows 11 x64 and x86 (the process token too). `ImpersonateLoggedOnUser` still works: it duplicates a
  primary token first. B99's identification-copy rule now sees impersonation tokens only. Test:
  `dlls/advapi32/tests/security.c` (`test_primary_thread_token`, passes on Windows 11 at both widths).

## B254: a pending package context never follows a token into an impersonation duplicate (2026-12-06)

Found in the review of the app-service broker. `set_token_package` gives an unused primary token a package context
that is pending until the first executable image of the process it starts is checked against the application. The
context followed every duplicate, so a desktop program could duplicate its own token as primary, give it any
installed application's context, duplicate that as an impersonation token, impersonate it and open a pipe. The Wine
server records that token as the pipe client's (B147), so a pipe server would read a package identity that no
executable ever vouched for.

Changes:
- `server/token.c` (`token_duplicate`): a checked context follows every duplicate as before. A pending one follows
  only primary duplicates (the activation manager and `CreateProcessAsUser` start the application with those, and
  the image check settles them); an impersonation duplicate of a pending token gets no context.
- Tests: `tests/uwp/appservice/broker` (`brokertest`): own token, primary duplicate with a package (set, pending,
  readable), impersonation duplicate without (`STATUS_NOT_FOUND`); the broker's pipe opened while impersonating it
  sees a desktop program (`HOST` refused, no family at the provider).
## ntdll: a Wine path variable that cannot be converted is removed (2026-12-06)

Found in the review of the app-service broker, which takes `WINECONFIGDIR` as the process's own prefix (its catalog).
`add_path_var` (`dlls/ntdll/unix/env.c`) sets `WINEHOMEDIR`, `WINECONFIGDIR`, `WINELOADER` and `WINEDLLDIR*` at every
process start. When `unix_to_nt_file_name` failed it returned at once, so a value inherited from the parent stayed in
place (and the buffer returned with `STATUS_NO_SUCH_FILE` leaked).

Changes:
- `dlls/ntdll/unix/env.c` (`add_path_var`): on a failed conversion the buffer is freed and the variable removed, as
  for a missing path. Practically unreachable for the configuration directory, which exists while Wine runs.

## windows.applicationmodel: the AppServiceConnection client end (app services phase 3, 2026-12-06)

`docs/uwp/APP_SERVICES.md` §3. Wine branch `claude/appsvc-client` (on the broker's `claude/appsvc-broker-proto`).

Changes:
- `include/wine/appservice_valueset.h` (new, in `include/Makefile.in`): the message encoding of a ValueSet, shared by
  both ends; test `dlls/windows.applicationmodel/tests/valueset.c` (round trips, unsupported types, hostile input,
  20000 mutations).
- `include/wine/appservice_host.h` (new, in `include/Makefile.in`): the private provider export's types.
- `dlls/windows.applicationmodel/appservice_link.c` (new), `appservice_private.h` (new): the process's pipe to its
  session's broker; starts `system32\appservicebroker.exe` for an ordinary caller when none runs (KNOWN_BUGS BAPPS-1
  for AppContainer callers); checks the pipe's server image first.
- `dlls/windows.applicationmodel/appservice.c`: rewritten: OpenAsync, SendMessageAsync, RequestReceived with
  deferrals, SendResponseAsync, ServiceClosed and Close as measured on Windows 11.
- `dlls/windows.applicationmodel/windows.applicationmodel.spec`: `WexAppServiceHost` (`-private`), for
  windows.applicationmodel, phase 4's twinapi.appcore and the phase 3 fixture only; HOST is still decided by the
  broker.
- `dlls/windows.applicationmodel/Makefile.in`: `appservice_link.c`.
- Tests: `tests/uwp/appservice/client` (`clienttest`, `run-client.sh`): 37 checks, x64 and x86, all pass.

Review round (E1-E4, 2026-12-06):
- `include/wine/appservice_valueset.h`: a StringArray's count against the item cap before its table is allocated
  (E1); a set's entries decoded first, sorted by key (a key twice: E_INVALIDARG) and inserted in ascending order (E2).
  Tests in `tests/valueset.c` (`test_hostile_big`: a StringArray over the cap; 524288 descending keys, about 0.4 s).
- `dlls/windows.applicationmodel/appservice_link.c`: the receiver budget (E3, `APPSERVICE_RECEIVER_BUDGET` in
  `appservice_private.h`; owed acknowledgements, buffers that grow with the chunks); a provider's requests and close
  held until its host callback returned (E4); the process token only for starting the broker, with the broker's
  current directory the system directory; re-HOST after the pipe breaks (five times at most).
- `dlls/windows.applicationmodel/appservice.c`: a request keeps its bytes counted until it is destroyed; a request
  after its end closed is not raised; the open and send workers drop their references before completing.
- `include/wine/wex_pipe.h`: `wex_token_is_ordinary_unelevated` (the broker's own check and the client's starting
  rule); `wex_token_is_ordinary` unchanged.
- `dlls/windows.applicationmodel/tests/model.c`: the AppServiceConnection test waits for OpenAsync, which now
  completes on another thread.
- Fixup (the review's condition): re-HOST retries with backoff (1, 2, 4 ... s, 60 s at most, 20 tries per outage,
  ERR when it gives up), one rehoster per process, the count starting again with each HOSTED; work is queued only
  after `as_cs` is left (N1), and a WORK_INCOMING that cannot be queued runs at once (N2).

The session starter (closes BAPPS-1, 2026-12-06):
- `dlls/windows.applicationmodel/appservice_link.c`: with no broker pipe, wexhost's `WexAppServiceStartBroker`
  first (by name from system32's `wexhost.dll`, for every caller); an ordinary process without a starter starts the
  broker itself as before. The pipe wait is 10 s. WineExplorer's side: wexhost's export and Unix call
  (`appsvc_start`, `StartServiceByName` on the session bus), `src/wex-appservice-start`, the session-bus service
  file (`installer/dbus/session`), `package-wine.sh`. APP_SERVICES.md §3, "The session starter".
- `dlls/windows.applicationmodel/appservice_link.c`, the fixup's follow-ups: the rehoster on a re-armed threadpool
  timer (no WORK_REHOST); a lazy re-HOST over the next link after the rehoster gave up (BAPPS-2).
- Same file, review round (C2, N1): the app's own `WexAppServiceHost` bumps a host generation and drops the lost
  callback, so no rehoster registers an old callback over it; the pipe wait counts from after the starter's call.
  WineExplorer's side (C1): the starter gives the broker a whitelisted environment (KNOWN_BUGS BAPPS-3 for the bus).

## App services 3f review nits (2026-12-06)

Wine `claude/appsvc-3f-nits` c31242a6 (on development 15bd6090):

- `include/wine/wex_appx_record.h`: the machine catalog is named once, `WEX_RECORD_MACHINE_CATALOG`
  (`C:\ProgramData\WineExplorer\appx-catalog`) and `WEX_RECORD_MACHINE_CATALOG_UNIX` (its path in the prefix).
- `dlls/kernelbase/version.c` (`catalog_path`): the package APIs read the machine catalog at that fixed path, not
  through `%ProgramData%`, which a process can change in its own environment.
- `server/uwp_context.c` (`split_full_name`): a full name is checked by the header's `wex_record_valid_full_name`;
  the function only finds the name's end and the publisher id. Test: `tests/uwp/u1_3/run-wine-deps.sh` (x64 and x86,
  as root and as an ordinary user, the mode-000 record row included).
- W2, same branch: `include/wine/wex_appx_record.h` `WEX_RECORD_MACHINE_STORE` (`C:\Program Files\WindowsApps`) and
  `wex_record_machine_root`; `server/uwp_context.c` (`uwp_context_from_aumid`, `dependency_classes`) treats a machine
  catalog record whose root is not that folder's `PackageFullName` as corrupt, and `dlls/kernelbase/version.c`
  (`package_record_read`) does not count it as a package. Same test, two rows more.

## DXGI output ownership as on current Windows (2026-12-07)

Wine `claude/dxgi-ownership-windows` 1f0849a3 (871f39fe and the review's test fix; on development b86dd104), owner's
decision after the BNPAD-4 probes:

- `dlls/dxgi/output.c` (`dxgi_output_TakeOwnership`): returns S_OK without taking VidPN ownership, for any argument
  (NULL included), and DXGI_ERROR_INVALID_CALL for a Direct3D 12 device, as measured on Windows 10 19045 and Windows
  11 26300 with a real WDDM driver (`tests/probes/dxgi_ownership_probe.c`, 64 and 32 bit). Before, Wine took exclusive
  ownership through D3DKMT and refused a second factory, a shared take and a D3DKMT holder, as older Windows did; that
  path stays, tested, behind `WINE_EXPERIMENTAL=dxgiownership`. Nothing in Wine reads the ownership; programs that
  call TakeOwnership now get Windows' answers.
- `dlls/dxgi/tests/dxgi.c`: `test_output_ownership` and `test_output_ownership_factories` expect current Windows and
  accept older Windows as broken() (`ownership_ok`); on Wine they set `WINE_EXPERIMENTAL` themselves (`none` for the
  default pass, d3d12 included, then `dxgiownership` for a second pass, the caller's value restored), so a run with
  the switch already in its environment still passes. The fullscreen d3d10 check loses its todo_wine; a Direct3D 12
  device case is new.
- Tests (wexgpo2, development b86dd104 stock and with the change, wined3d/d3d11/d3d10core/dxgi built from it on the
  1181 runtime, Xvfb, 64 and 32 bit): dxgi 67 failures both ways with the same failure lines (the display-mode cases
  of batch 1182), 59 tests more (the experimental pass), 2 todos fewer. 1f0849a3's tests, run with
  `WINE_EXPERIMENTAL` unset and with `=dxgiownership`: the same failure lines both ways.

## BNPAD-4: DXGI factories share one wined3d adapter (2026-12-07)

Wine `claude/dxgi-shared-adapter` b5377327 (c164dc7b and the review fixes; on development ac795fec):

- `dlls/wined3d/directx.c` (`wined3d_init`, `wined3d_decref`), `wined3d_main.c`, `wined3d_private.h`: the wined3d
  objects made with creation flags 0 (DXGI and DXCore; Direct3D 10 and 11 make a factory for each device) share one
  adapter, which the process keeps for the next factory. Before, every factory initialised a new adapter (GL contexts and
  format test draws): 300 to 970 ms per factory and 400 to 880 ms per D3D11CreateDevice in the UWP lab (llvmpipe). The
  Windows App SDK makes a device for each popup window, so Notepad's menus stayed an empty box that long.
- A factory made after a display was added or removed, or after the primary adapter's LUID changed, gets a new adapter
  with the new outputs (a new factory on Windows sees them); the old one lives until its last factory is released.
  Direct3D 9 and older keep one adapter per object.
- Output ownership (`IDXGIOutput::TakeOwnership`) stays per factory: the D3DKMT device that owns an output moved from
  the output to the wined3d object (`output_kmt_devices`, made on the first TakeOwnership, destroyed with the object,
  which drops what it owns). `wined3d_output_take_ownership` and `wined3d_output_release_ownership` take the wined3d
  object; `dlls/dxgi/output.c` passes its factory's. New dxgi test `test_output_ownership_factories`.
- Lab: after the first, a factory takes 0.1 ms and a device 23 to 51 ms (64 and 32 bit). Notepad's File menu was filled
  2.5 to 2.9 s after the click before, 1.3 to 1.5 s after in two of three runs (the third lost its time before the device).
- Tests (lab s1171c, wined3d and dxgi before and after 0b684126 in turn, 64 and 32 bit): dxgi 67 failures both ways
  (lab environment; the new test passes), dxcore and d3d10core 0 failures, d3d11 562560 tests and 48 failures both ways,
  the same failure lines. With c164dc7b alone the new test fails twice (second factory takes the output; its release
  drops the first's). d3d11 needed a lab-only guard in `test_keyed_mutex`: the s1171c tree's OpenSharedResource of a
  GetSharedHandle handle on a second device returns E_INVALIDARG and the test then crashes on the NULL texture, with
  and without this change, ending the run after the shared-resource tests. The clean development build is batch 1182's.

## BNPAD-3: a partial DirectComposition draw keeps the rest of the surface (2026-12-07)

Wine `claude/dcomp-draw-confine` 07a2b461 (cd6e5c8a and the review nits; on development 15bd6090):

- `dlls/dcomp/device.c`: between BeginDraw (or ResumeDraw) and EndDraw (or SuspendDraw) a surface's texture carries the
  update rectangle as private data, which d2d1 adds to its scissor rectangle, so a Direct2D Clear of the whole target stays
  inside the rectangle. Measured on Windows 11 (`tests/uwp/alpc/dcomp-clear-probe.cpp`): drawing on what a partial
  BeginDraw hands out is confined, the rest of the surface keeps its pixels. Notepad's compositor redraws one button of its
  menu strip this way; before, Edit, View and the formatting toolbar vanished when the File menu opened or closed.
- `include/wine/d3d11_update_rect.h` (new, listed in `include/Makefile.in`): the private-data GUID, until now defined in
  `dlls/d3d11/device.c` and `dlls/d2d1/device.c` each; both include the header now. One owner sets a texture's
  rectangle (XAML's atlas through d3d11 slot 6, a surface's own texture through dcomp); a released surface takes it off.
- Test: `dlls/dcomp/tests/dcomp.c` (`test_surface_partial_clear`): 0 failures in the lab (64 and 32 bit), 6 without the dcomp
  change; on Windows 11 the texture checks pass at both widths.

## B261: a texture shared with a legacy (KMT) handle opens on another device (2026-12-07)

Wine `claude/b261-kmt-shared` 7bfb70ba (on development e5b64328):

- `dlls/dxgi/resource.c`: one helper (`dxgi_resource_shared_desc`) builds a shared Texture2D's D3DKMT description
  and its shared memory for both handle kinds; `GetSharedHandle` now stores them in the KMT resource, with the
  keyed mutex's global handle (a texture shared without NTHANDLE gets a mutex with one). A resource's keyed mutex
  is destroyed with it, so one held at the end is abandoned and another device's `AcquireSync` returns
  WAIT_ABANDONED, as on Windows.
- `dlls/d3d11/device.c`: a device creates a D3DKMT device on its adapter on first use (destroyed with it);
  the legacy `OpenSharedResource` queries and opens the resource and its keyed mutex with it, as
  D3DKMTQueryResourceInfo and D3DKMTOpenResource2 require, and builds the texture the way
  `OpenSharedResource1` does (`d3d11_device_open_shared_texture2d`, shared by both).
- `dlls/d3d11/tests/d3d11.c`: the shared-resource and keyed-mutex checks that pass are no longer todo.

A texture shared through `GetSharedHandle` now moves to shared system memory at its first call, as the NT
path already did. Known leaks, older than this change: the opened D3DKMT resource when building the texture
fails (both paths), and `kmt_resource`, which dxgi never destroys. The D3DKMT device is destroyed after wined3d.

Before: every legacy open failed with E_INVALIDARG and the d3d11 test crashed (4 tests counted). After: d3d11
0 failures at both widths (562,796 tests), d3d10core 0, dxgi unchanged (67 display-mode cases under Xvfb).

## B260: an elevated process gets no environment from the requester (2026-12-06)

Wine `claude/b260-elevate-env` e3d85a41 (on development 15bd6090):

- `dlls/shell32/shlexec.c` (`execute_with_broker`) and `dlls/msi/custom.c` (`msi_install_through_broker`) pass no
  environment block to `WexElevateRun`. The broker (`wexelevate` `launch`) builds the elevated process's block from
  the full token (`CreateEnvironmentBlock`) and ignores a block sent with `WEXELEVATE_ENV_INHERIT`, as on Windows,
  where an elevated process never gets the requester's environment.

## BNPAD-5: Notepad's menus show their backdrop (2026-12-07)

Wine `claude/bnpad5-visual3` bd3768c2 (on development b86dd104):

- `include/dcomp.idl`: IDCompositionVisualDebug and IDCompositionVisual3 (IIDs and order from the 10.0.26100 SDK). The
  SDK's `SetTransform` overloads of Visual3 are `SetTransform3D` here, because C has no overloads across inherited
  interfaces; widl gives the later overload of a pair the `_1` suffix and puts it first, which is the MSVC vtable order.
- `dlls/dcomp/device.c`, the visual:
  - Slots 22-33 are VisualDebug and Visual3: SetVisible and SetOpacity (value or animation) are drawn, SetDepthMode and
    SetOffsetZ are stored, a 3D transform is stored and not drawn (one FIXME), heat maps and redraw regions are FIXMEs.
    QueryInterface answers both IIDs from version 2. The Windows App Runtime takes the backdrop path only with them.
  - x86_64 private slots 36 and 37 return S_OK (host traces: 36 is called from the runtime's FrameworkUdk and returns 0,
    with NULL arguments in Wine; 37 about ten times per popup, no visible effect). Before, 37 aborted Notepad.
  - A child visual stays in its parent after its last Release and goes when it is taken out (RemoveVisual,
    RemoveAllVisuals) or its parent goes. Measured on Windows 11 (`tests/uwp/alpc/dcomp-addvisual-ref-probe.cpp`):
    AddVisual leaves the child's count unchanged and the tree keeps it. The runtime releases the visual opened from a
    popup's backdrop handle right after adding it; Wine freed it and the backdrop never reached the popup.
  - A scene shown through a target's auxiliary producer keeps surfaces of every D3D device (dxgi reads each surface back on
    its own device). The popup's content is drawn on the runtime's device and the backdrop on another component's; the
    one on another device than the first surface was left out (a blank popup, or the items without a backdrop).
- Tests in `dlls/dcomp/tests/dcomp.c`: `test_visual3` (interfaces, visibility and opacity drawn, a released child keeps
  showing until RemoveAllVisuals) and the "two D3D devices" case of `test_shared_visual_portal_cases`. Lab (U1 guest,
  s1184): x86_64 2804 and i386 2796 tests, 0 failures; the old device.c fails the kept-child and two-device checks.
- Notepad 11 in the lab: the File and View menus show their items over the #f9f9f9 backdrop, with the opening slide. The
  thick black border around the menus is left (a separate row).

## BNPAD-8: Direct2D layers, primitive blends and effect images (2026-12-07)

Wine `claude/d2d-effects-render` 7927d796 (on development dc1db76d):

- `dlls/d2d1/device.c`, `d2d1_private.h`: PushLayer and PopLayer (both overloads) on bitmap targets, where they were
  stubs. A layer belongs to the target it was pushed on: drawing on that target (Clear and the queued Direct3D objects of
  private slot 15 included) goes to a transparent bitmap (a copy with INITIALIZE_FROM_BACKGROUND or the old ClearType
  option), also while other targets are set in between. PopLayer draws it on what was drawn on at the push through the
  geometric mask (push transform after the mask transform), content bounds, opacity and opacity brush, with the current
  primitive blend. A pop on another target or without a push fails with D2DERR_PUSH_POP_UNBALANCED and EndDraw draws the
  layers left and fails the same way. IGNORE_ALPHA is a FIXME. The lifted compositor draws each menu's shadow in such a
  layer on a 96x96 texture and sets two other targets inside it; without the layer the card's opaque shape stayed in the
  shadow texture and became the thick black border around Notepad's menus.
- `dlls/d2d1/device.c`: the primitive blend is applied per draw (it was stored only): copy, min, add and max get blend
  states made on first use. FIXME: Windows' min is min(src + (1 - src.a), dst); plain min here.
- `dlls/d2d1/effect_render.c` (new), `effect.c`, `device.c`: DrawImage draws effect images of the 2D affine transform,
  Gaussian blur and shadow effects, computed on the CPU from read-back bitmap inputs (other effects: a FIXME, not drawn).
- Measured on Windows 11 with WARP: `tests/uwp/alpc/d2d-layers-probe.cpp` (layers, blends) and
  `tests/uwp/alpc/d2d-effects-probe.cpp` (effect bounds and values). Test `test_layers` in `dlls/d2d1/tests/d2d1.c`; lab
  (U1 guest, s1184): x86_64 24310 and i386 23874 tests, 0 failures (min marked todo).
- Notepad 11 in the lab: the File menu shows its card with a light border and soft shadow, no black band.
- Review fixes (Wine `claude/d2d-effects-render` 07f4a53a and test fix ecc16e01, after the orchestrator's review of
  7927d796; lab: d2d1 x86_64 24610 and i386 24174 tests, 0 failures, Notepad's File menu without the band):
  - The layer bitmap is always premultiplied (B8G8R8X8 becomes B8G8R8A8), so a layer on a target that ignores alpha
    (window, DC and many DXGI surface targets) no longer turns what it leaves transparent into black. It is GDI
    compatible when the target is, so GetDC works inside a layer.
  - Effect readback takes the device lock around the immediate context.
  - Clips and layers nest: PopLayer with a clip still pushed inside the layer, and PopAxisAlignedClip of a clip pushed
    before a layer that is still pushed, fail with D2DERR_POP_CALL_DID_NOT_MATCH_PUSH (measured). EndDraw drops the
    clips pushed inside layers it pops. The content-bounds clip of PopLayer is popped only when it was pushed.
  - BeginDraw drops layers that a previous frame left (EndDraw on a command list target does not reach them).
  - A blur pass costing more than 2^28 kernel taps is not drawn (FIXME) instead of stalling.
  - Tests: layers on an ignore-alpha target, clip and layer nesting, DrawImage of a shadow effect (exact at deviation 0,
    within 6 of Windows at deviation 2); the probe got cases 6-8 for these.
- Follow-ups (not done):
  - Every PushLayer creates a texture of the whole target (about 32 MB at 4K) and ignores the ID2D1Layer passed for
    reuse; sizing it to the content bounds needs offset drawing.
  - Blur and shadow run on the CPU in O(pixels x kernel width); Windows blurs a downsampled copy on the GPU.
  - INITIALIZE_FROM_BACKGROUND on a B8G8R8X8 target starts transparent (the formats cannot be copied); on an
    ignore-alpha target the copy keeps the target's alpha channel, which drawing keeps at 1.
  - D2D1_LAYER_OPTIONS1_IGNORE_ALPHA and Windows' min blend formula.
- Test cleanup and effect bounds (Wine `claude/d2d-tests-cleanup` 463cc769, after the test review of 2026-12-08):
  - `dlls/d2d1/effect_render.c`, `device.c`, `d2d1_private.h`: GetImageLocalBounds gives the bounds of effect images
    the renderer draws (bitmap inputs through affine transforms, blur and shadow; DIPs in DIPS unit mode). Transform
    corners are rounded outwards; blur and shadow grow by ceil(3 sigma), a hard-border blur not at all. Windows blurs a
    downsampled copy and grows irregularly (sigma 2 on a 64 px input: -5..70), so the tests allow 1 px; Wine's
    affine bounds tests stay todo where Windows is a pixel wider than the exact box.
  - `dlls/d2d1/tests/d2d1.c`: `test_layers` is now `test_push_layer`; the blends got `test_primitive_blend`; the shadow
    and blur drawing moved to tables in `test_effect_shadow` and `test_effect_gaussian_blur` (values from probe case 5)
    with shared pixel-check helpers; `get_bitmap_pixel_at` reads back in the bitmap's own format. Lab (U1, s1184):
    x86_64 24766 and i386 24330 tests, 0 failures.
  - WE: `tests/uwp/lab-helpers/np-menu-band.sh` checks Notepad's File menu for the band in the lab (fails on s1184
    without BNPAD-8, passes with it); the probe's case 8 moved to the effects probe as case 5.
- Effect DPI (Wine `claude/d2d-effect-dpi` ee008daa, from the orchestrator's review of 463cc769): effect graphs are computed in
  pixels with bitmap inputs at their pixel size whatever their DPI, while the affine matrix (its translation, and the
  off-diagonal terms for unequal DPI), blur and shadow standard deviations, the image rectangle and the target offset
  are in the unit mode's units: DIPs, or pixels in D2D1_UNIT_MODE_PIXELS. Measured on the Windows 11 host
  (`tests/uwp/alpc/d2d-effects-probe.cpp` case 6, 144 DPI: a translation of 8 moves the image 12 px in DIPS mode and
  8 px in pixel mode; sigma 4 spreads 15 px and 10 px). `effect_render.c` scales them to pixels for rendering and
  bounds, and draws its result as a bitmap at the context's DPI, so one result pixel lands on one target pixel; before,
  at 144 DPI the result was drawn 1.5 times too large and the translation was taken as pixels. Test `test_effect_dpi`;
  its pixel-mode draws are todo for BNPAD-10 (Wine scales all drawing by the DPI in pixel mode).
- Pixel unit mode (BNPAD-10, Wine `claude/d2d-unit-mode-pixels` 84e1cf23, on `claude/d2d-effect-dpi`): in D2D1_UNIT_MODE_PIXELS
  Windows draws everything in pixels on a context of any DPI: coordinates, stroke widths, clips, layer bounds, font
  sizes, and bitmaps at their pixel size whatever their DPI (DrawBitmap's default and source rectangles, DrawImage,
  bitmap brushes); in DIPS mode all of these are scaled by DPI/96 (measured on the Windows 11 host at 144 DPI:
  `tests/uwp/alpc/d2d-unitmode-probe.cpp`). Wine scaled by the DPI in both modes. `device.c` gets
  `d2d_device_context_get_unit_scale` (DPI/96, or 1 in pixel mode) and uses it for the vertex transform,
  PushAxisAlignedClip, the layer's full-target rectangle, glyph-run analysis, glyph bitmaps and their bounds,
  GetGlyphRunWorldBounds, the recommended rendering mode, GDI-compatible layouts, the text renderer's pixels per DIP and
  the minimum underline and strikethrough thickness; DrawBitmap sizes bitmaps in the context's units, and
  `d2d_brush_fill_cb` (`brush.c`) takes the bitmap's pixel size in pixel mode. `effect_render.c` uses the shared helper.
  Tests: `test_unit_mode_drawing` (fills, lines, bitmaps, image, bitmap brush, clip and layer at 144 DPI in both modes),
  and `test_effect_dpi`'s pixel-mode draws are no longer todo. Lab (U1, s1184), both widths: d2d1 x86_64 25358 and
  i386 24922 tests, 0 failures (16 fewer todo); d3d10core 0 failures; dwrite analyzer and font 0 failures, layout 3
  (font fallback `MapCharacters` at layout.c:5401/5403/5439, the same with the original d2d1: the lab's fonts).
- Review fixes for BNPAD-10 (Wine 782da8b8, orchestrator's review of 84e1cf23):
  - ClearType glyph runs were three times as wide in pixel mode at every DPI: the 3x1 texture got its narrowing from a
    tripled bitmap DPI, which pixel mode ignores. The glyph bitmap is now at the unit DPI and the brush transform
    narrows it by 3 (the same matrix as before in DIPS mode). Measured: ClearType and grayscale text cover the same
    box with the same number of dark pixels in both modes at 96 and 144 DPI; `test_unit_mode_text` checks that, and
    fails without the fix (375 against 271 dark pixels in pixel mode).
  - A layer keeps the unit mode of its push: PopLayer draws its content bounds, mask and full-target rectangle in
    that mode, also when SetUnitMode changed in between (measured: push in DIPS, pop in pixels gives 15,15-30,30; the
    other way 10,10-20,20).
  - Tests for a full-target layer and a scaled, wrapping bitmap brush in pixel mode (measured).
  - Lab: d2d1 x86_64 25580 and i386 25144 tests, 0 failures; Notepad's File menu unchanged (np-menu-band PASS).

## BNPAD-9: a partial DirectComposition draw gets a texture of its own (2026-12-08)

Wine `claude/bnpad9-menu-items` 952b3b73 (a6a2eb21, the review fixes 4d1db460 and the review's nits 952b3b73; on
development 7926771b):

- `dlls/dcomp/device.c`: a BeginDraw with a rectangle smaller than the surface hands out a new texture of the surface's
  size, the rectangle seeded with the surface's pixels, at the same offset as before; EndDraw copies only the rectangle
  into the surface, which keeps showing its old content until then. On Windows the texture is an atlas at least the
  surface's size (the BeginDraw texture-size tests) and nothing drawn outside the rectangle reaches the surface. BNPAD-3
  confined only Direct2D drawing (a scissor rectangle from private data, which the update texture now carries); Notepad's
  compositor redraws one item of the File menu (`BeginDraw((15,102)-(237,130))` on the 252x443 popup surface when the
  pointer leaves), and every other item vanished. A resize or a new BeginDraw drops a suspended partial draw.
- A BeginDraw nested in a partial one, measured on Windows 11 26300 (`tests/uwp/alpc/dcomp-nested-probe.cpp`, run from
  C:\Excluded; surfaces of IDCompositionDesktopDevice::CreateSurface and of a surface factory behave alike): it succeeds
  and hands out the same texture (a 1024x832 atlas for a 300x200 surface; offsets 323,21 for (20,20)-(100,100) and
  363,61 for (60,60)-(160,160)); after EndDraw what was drawn in either rectangle shows, and every pixel drawn in
  neither keeps the surface's content: the nested rectangle when it is not drawn, the corners of the two rectangles'
  bounding box, the rest of the surface after a nested BeginDraw(NULL). A Direct3D clear of the whole atlas changes only
  the rectangle. Wine hands out the same update texture, EndDraw takes the bounding box, and the part a nested
  BeginDraw adds (up to four strips around the earlier rectangle) is seeded from the surface under the device's lock.
  One difference remains: Wine takes the bounding box, Windows the two rectangles, so what a caller draws in the box's
  corners after a nested BeginDraw (a Direct3D clear of the whole texture) reaches the surface here and not on Windows,
  which confines such a clear to the rectangle (case 4). Notepad does not draw there.
  (A version-1 device of DCompositionCreateDevice refuses the nested BeginDraw with
  DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED, 3 runs of 3, probe case 6; Wine's `test_surface_begin_end_Draw` expects
  S_OK there through IDCompositionDevice2, as the desktop device gives (case 5). Not changed: BNPAD-12.)
- Review fixes (Session 0 reviewer): the nested seeding above (before, the added area came back as zeros); the update
  texture is created from the surface's description taken under the lock, and BeginDraw fails with
  DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED if the surface was resized meanwhile, or if the rectangle, checked before
  the lock, no longer fits it (a nested BeginDraw too); the update rectangle comes off the update texture before it is
  released.
- Tests in `test_surface_partial_clear`: a Direct3D clear of the whole texture of a partial BeginDraw (3 failures at each
  width before the change), and the three nested cases of the probe with its measured pixels (9 failures at each width
  with the first version, a6a2eb21). Lab (U1, s1184; again with 952b3b73): dcomp x86_64 2858 and i386 2850 tests,
  0 failures; dxgi failures identical with and without the change (the display's mode-switch and fullscreen cases).
- `tests/uwp/lab-helpers/np-menu-band.sh` also fails when the File menu loses its items after the pointer leaves it
  (dark pixels inside the card in shot 04: 188 with the bug, 3452 with the fix) and takes `--shots DIR` for an earlier
  run.

## BNPAD-11: a delegated island gets its pointer leave when the pointer leaves for another thread's window (2026-12-09)

Wine `claude/bnpad11-hover` 1baff8b3 (b177653d and the review fix; on development 5eaf6ab2):

- `dlls/win32u/message.c`, `ntuser_private.h`: with delegated input the island's thread posts the delegate's
  WM_POINTERLEAVE when a move it retrieves is no longer over the island. A move onto a window of another thread, or onto
  the desktop, is retrieved by that thread and never reached the check (B226), though Windows sends the leave (measured,
  DESIGN_DELEGATED_INPUT point 16). Notepad's editor is a window of another thread: after a click on File and a move
  straight to the editor, the last item crossed ("Open") stayed highlighted (lab trace: one delegated move at 215,178 in
  the popup, none after). While an island has the hover a system timer of its thread (`SYSTEM_TIMER_POINTER_LEAVE`,
  100 ms; TrackMouseEvent's leave tracking polls the same way) looks at the window under the cursor and posts the leave
  once that window is not one of the thread's own; over a window of the thread the next move still posts it. While a
  mouse button is down (async state) the timer waits; a press released elsewhere no longer blocks it: the stale delegate
  B225 leaves is dropped and the leave posted (review fix, Session 0 reviewer: before, the timer kept waking the thread
  every 100 ms while the pointer rested outside). The leave waits for the next move when a transparent window of the
  thread lies over another thread's window, or when an island is hidden or moved away under a still pointer.
- Lab (U1, s1184): `tests/uwp/alpc/delegated-stress-probe.c` "leave to another thread's window" and "leave to the bare
  desktop" give 1 leave (0 without the change), "leave to a same-thread window" 1 as before; the new "drag-out ..., rest"
  scenarios give 1 leave and no WM_SYSTIMER after it (b177653d: 0 leaves, 6 ticks in 600 ms); every other scenario and
  plain Win32 at 64 and 32 bit unchanged. Notepad: the item's highlight clears after the pointer leaves the menu for the
  editor (shots of the row's sequence and of a re-entry and second exit); hover inside the menu unchanged.

## B196, B197, B190: hangs, leaks and minor defects from the UWP code review (2026-12-09)

Wine `claude/uwp-review-defects` 06a974fc (5a883924 and the review fixes C1/C2; on development 5eaf6ab2). Hangs
(B196):

- `dlls/windows.ui/accountssettings.c`: showing the account settings pane no longer waits up to 10 s for the
  AccountCommandsRequested deferrals on the UI thread. No pane is drawn and nothing reads the commands; the deferral
  count only keeps the arguments alive.
- `dlls/coremessaging/dispatcher.c`: the ShutdownCompleted handlers are called and released one by one without the
  queue's lock. Before, a handler that waited for another thread using the queue deadlocked. A
  remove_ShutdownCompleted meanwhile takes a handler not yet called off the list. For the one being called, it waits
  until the queue let go of it, except on the raising thread.
- `dlls/combase/roapi.c`: an agile reference's Resolve no longer holds its lock across the call into the object's
  context (the delayed marshal) or across the unmarshal, which may call another apartment. Each Resolve reads the
  marshal data through a stream clone of its own. The marshal takes the lock only inside the object's context, where
  it calls no other apartment; the first Resolve marshals and a later one finds the stream. The object is still
  AddRef'd and released only in its own context (the roapi tests check that).
- `dlls/twinapi.appcore/core_application.c`: CoreApplication.Exit pumps messages while it waits for the Exiting
  handlers on the thread that called Run, on a duplicate of Run's event handle. A WM_QUIT it takes is posted again
  and ends the wait (review C1), so the thread's own loop still sees it. No test: the wait needs
  CoreApplication.Run with a view.
- `dlls/twinapi.appcore/clipboard.c`: no lock of ours is held while the clipboard is open (GetClipboardData and
  EmptyClipboard send messages to the clipboard owner); OpenClipboard alone serialises the threads, with up to 50 tries.

Leaks and minor defects (B197):

- `dlls/windows.ui/window.c`: a CoreWindow released without being closed clears its native window's user data. It
  destroys that window, or posts WM_CLOSE to it from another thread, so teardown messages no longer reach the freed
  object.
- `dlls/dxgi/factory.c`, `dlls/win32u/dce.c`, `include/wine/dcomp_underlay.h`: a repaint no longer retriggers
  itself. The repaint flushes the target's window surface, and that flush asked the same sink for a repaint again.
  While dxgi repaints, the sink window carries `__wine_dcomp_repainting` (the thread id), and the flush posts no
  request from that thread; requests from other threads still arrive (review C2: dropping everything queued after
  the repaint could lose a commit's request). (Destroying the composition
  window from another thread was already fixed by B169's `dcomp_destroy_window`.)
- `dlls/combase/apartment.c`: `ensure_mta` keeps one implicit MTA reference per thread. A thread without an
  apartment of its own took another on every RoGetActivationFactory, and only the last was released.
  `dlls/combase/usrmarshal.c`: HSTRING_UserFree frees the string in every context; LOCAL's unmarshaled copy leaked.
- `dlls/coremessaging/dispatcher.c`: the WM_DQ_TIMER and WM_DQ_SHUTDOWN messages still queued at the shutdown
  carry references. Their references are released before DestroyWindow, and nothing is posted once the window is
  taken away under the lock.
- Out-parameters set on failure: the COMPOSITOR_STUB methods, the windows.ui dispatcher's async getters after
  Close, and the roapi stubs (GetRestrictedErrorInfo, RoRegisterActivationFactories' cookie,
  RoGetServerActivatableClasses' list, DllGetActivationFactory). The coreui session and generic slots are not
  changed: their signatures are unknown, so which arguments are out-parameters is unknown too.
- `dlls/dataexchange/main.c`: DllGetActivationFactory answers only CoreDragDropManager.

B190's open part: `dlls/wintypes/map.c` changes the map first and releases the values it took out afterwards,
without the multi-threaded map's lock (Insert's replaced value, Remove, Clear). Before, a value's destructor that
used the map found a cleared entry in the single-threaded map and deadlocked on the lock of the multi-threaded one.

Tests: `coremessaging`'s `test_shutdown_completed_handler_waits` (a handler waits for a thread that adds and removes
a ShutdownCompleted handler) and `wintypes`' `test_map_reentrant_release` (a value whose destructor looks itself up
in a PropertySet, through Insert, Remove and Clear, on a thread with a time-out). Both fail with the old modules
(a 3 s time-out, a deadlock) and pass on Windows 11 26300 (run from C:\Excluded) and on Wine, 64- and 32-bit; Windows
refuses a dedicated queue thread without COM, so the test asks for an STA. Lab (U1, s1184), 0 failures at both widths:
combase roapi 746 and string 598, ole32 compobj 1229, marshal 1249/1252 and usrmarshal 750, coremessaging 294,
wintypes 1464, dataexchange 32, twinapi.appcore activities, datatransfer, twinapi and viewmode, windows.ui
accountssettings, compositor, corewindow and uisettings. A first version of the Resolve change AddRef'd the object
outside its context, and the roapi context tests caught it (15 failures).

## BNPAD-4: a WinUI popup shows nothing before its first frame (2026-12-09)

Wine `claude/bnpad4-unshaped` 903cefd5 (34310c65 and the review fix C1; on `claude/uwp-review-defects` 06a974fc):

- `dlls/dcomp/device.c`, `dlls/wined3d/swapchain.c`, `include/wine/dcomp_underlay.h`: a top-level window without a
  redirection bitmap that dcomp makes a glass sheet (WinUI's `PopupWindowSiteBridge` for menus and flyouts) is shaped by
  wined3d from its first composed frame where nothing blends its alpha (no DwmAlpha). Until that frame the whole window
  showed its new window surface, which win32u fills white: Notepad's File menu was an empty white box for 0.3 to 0.6 s.
  On Windows such a window shows nothing before DComp draws. dcomp gives such a sheet an empty window region at
  CreateTargetForHwnd, marked `__wine_dcomp_unshaped` (a region the application set stays); wined3d's first shape
  replaces it, or removes it if the window is not shaped after all (DwmAlpha), and removes the mark. Only a window
  that is its own root with no descendant window of another process is marked: an empty region would leave such a
  child an empty visible region after later regions (review C1). wined3d honours the mark only while the region is
  still empty: a region the application set in between stays. Residual risk (review): a child window of another process
  that arrives after the mark and before the first frame (a dcomp top-level window hosting a WebView2 child) is the
  case the old shape comment warns about; when such an app is first in the lab, check that its WebView2 content shows
  after the first frame, else drop the mark in `dcomp_update_shape` when the window has such a child then.
- Side effects, accepted in review: before the first frame GetWindowRgn reports an empty region where Windows reports
  none (the shape after it was already a Wine region); a click in that time (about 1 s in the lab) goes to the window
  underneath (the editor, which may close the menu), where Windows hit-tests the window's rectangle (if it ever
  matters, winex11 could keep the input shape apart from the bounding shape). With DwmAlpha nothing changes: the white
  fill may still show until wined3d clears the surface at the first present (not measured).
- Lab (U1, s1184, X11 under Xvfb; the composition/Wayland session not measured; Notepad's File menu, 3 runs each):
  7 to 9 white-box shots per run before, 0 after; the menu appears 1.05 to 1.50 s after the click (0.97 to 1.74 s
  without the change in the same session). With C1: 0 white-box shots in 2 runs (0.68 and 0.60 s). dcomp tests 2804
  (64-bit) and 2796 (32-bit), 0 failures, before and after C1.

## winewayland.drv: the output list is readable by wexhost (2026-12-08)

`dlls/winewayland.drv/display.c`, `include/wexwayland.h` (D6, B263; Wine `claude/d6-b263`). The shell maps a hosted
native window's logical geometry onto Win32 pixels, which needs the origin of the output it is on in both spaces.
`wex_wayland_output_origins` (default visibility; found by wexhost with dlsym) returns, for a logical point, the nearest
output's logical origin, its Win32 origin (relative to the primary, as the display devices) and its scale. The output
collection and the nearest-output search of `wayland_output_layout_map` moved into two static helpers it now shares with
the new function; the mapping itself is unchanged. `wexwayland.h` gets the symbol name and the function type only (no
new file, so no `include/Makefile.in` line). Driver outputs stay the one source of truth.

## Fail-fast record trace (diagnostic, warn+seh; 2026-12-09)

Wine `claude/failfast-trace` b2f17d80 (34c3b2c5 and b2f17d80; on development 5fe369e2):

- `dlls/kernelbase/debug.c`: with `WINEDEBUG=warn+seh`, `RaiseFailFastException` now logs what it was given: the
  exception code, flags, the address as module+offset, the parameters, the thread's last error and last status and, for
  `STATUS_STOWED_EXCEPTION` (WinRT and WIL), each stowed entry (signature, HRESULT, form, thread, and the origin address
  as module+offset or the error text). Before, only the record pointer was logged, which said nothing about why a
  program gave up. The stowed layout is the public STOWED_EXCEPTION_INFORMATION_V1/V2 one. All reads are guarded by
  `__TRY`/`__EXCEPT_PAGE_FAULT`, parameters are capped at EXCEPTION_MAXIMUM_PARAMETERS and stowed entries at 8, and
  nothing runs when warn+seh is off. The module lookup (`GetModuleHandleExW`) takes the loader lock, so with warn+seh a
  fail-fast raised while another thread holds that lock waits for it before terminating (review note, accepted).
- Lab (U1, s1184, both widths built): it named BNPAD-14 as CoreMessagingXP's own fail-fast (code 0xe0464645 at
  CoreMessagingXP.dll+0x6279, no parameters, last error 0).

## winewayland.drv: the hosted client box and its frame share their rounding (2026-12-09)

`dlls/winewayland.drv/wayland_wex.c` (D6, BINT-7; Wine `claude/d6-bint7`). A hosted frame's size is its window rectangle
mapped to surface coordinates from absolute positions (`wayland_surface_reconfigure`); the client box inside it was mapped
from window-relative ones, each edge rounded from another origin. With no margin on a side the box could be 1 px larger
than the frame (853 against 852 at 150%, left 1000, width 1279; 640 against 639 at 200%, left 1001), and wexcomp's layout
transaction waited for its 2 s timeout. A new static helper `map_client_rect_to_frame` maps the rectangle from absolute
coordinates and takes the mapped frame's origin from it; the hosting request (`wayland_wex_update_hosting`), the resize
request and commit and the host rectangle kept after a resize use it. The other way, `resize_rect_from_surface` (a native's reported box to the window's physical rectangle) mapped the offset from the hole on its own, another origin: it was a pixel off for 28% of a sweep before and 16% with only the rounding above. It now solves every edge exactly (`physical_client_edge`: the window's current edge when it maps to the native's, else the nearest physical value that does).
No other file, no new header, no protocol change. Check: `scripts/wexbuild-root/wayland-frame-rounding.sh` compiles the
driver's own mapping functions and sweeps 21168 window and margin combinations at scales 1.25 to 3 (0 outside, and 0 of 148176 native boxes that do not map back; the old
mapping: 1486, the two cases above included).

## winebus.sys: the SDL bus idles when it serves no device (BINT-8, 2026-12-09)

`dlls/winebus.sys/bus_sdl.c`, about 35 lines: `sdl_bus_wait` called `SDL_WaitEventTimeout(&event, 10)` for ever; SDL2 implements
that as a loop of 1 ms sleeps, so the winedevice host of winebus spent about 9 ms of CPU a second (1000 wakeups) on an idle
desktop, with or without a joystick. Now, while the bus's own `device_list` (the devices winebus serves, not SDL's joystick
count) is empty, the loop calls `SDL_PollEvent` (where SDL's hotplug detection runs) and waits 100 ms on a condition variable
that `sdl_bus_stop` signals; as soon as a device is in the list the 10 ms path is the old one. Also `event.type` is set to 0
before the loop (the old loop read it after a timeout without a value). A pad SDL sees but winebus does not serve (a hidraw
one) is not in the list and so on the slow path, which loses nothing: its SDL events are ignored by winebus.
Lab (uinput virtual Xbox 360 pad, 32-bit and 64-bit XInput probes, 3 plugs each): connect seen 210-230 ms after the plug
(unchanged code: 200 ms), disconnect within 50 ms; winedevice 1 tick (10 ms) per 10 s idle and again after the unplug.
Idle desktop (`wayland-shell-cpu.sh`, 25 s): all processes 390-420 ms before, 240 ms after.

## win32u: the DWM backdrop property is read only in a process that has set one (BINT-9, 2026-12-09)

`dlls/win32u/dce.c` (`get_dwm_backdrop`), `window.c` (`NtUserSetProp`), `ntuser_private.h`, about 10 lines. `get_dwm_backdrop`
looked up `__wine_dwm_backdrop` on every window surface flush, a `get_window_property` server request that nearly always
finds nothing (a Start menu open: about 1600 of about 3000 property requests). Now `NtUserSetProp` records, in a process
flag, that this process has set the property, and the flush skips the lookup until then. Cross-process: only dwmapi sets
the property, and it refuses windows of other processes (`dwmapi_main.c`, `GetWindowThreadProcessId` checks), so a flag per
process is exact; a program that SetProps the name itself on its own window sets the flag too. The Wayland role, host,
group and focus properties are set by wexhost and wexshell across processes and are not covered (a per-window bit would
be needed); `__wine_dwm_alpha` (read by winewayland.drv, uxtheme and wined3d) is not covered either.
Lab (5 Start menu rounds, `wayland-shell-cpu.sh`, one run each, whole run traced): requests 64986 to 61492, property
requests 6960 to 3600, backdrop lookups 1644 to 0; CPU of the step: wineserver 340 to 240 ms, explorer 230 to 200 ms, all
processes 680 to 500 ms (noisy, load 0.5). Tests, both widths: win32u `win32u` 0 failures; user32 `win` the same two
failures as before the change (SendInput and the transparent-window hit test, Xvfb); d3dkmt fails on missing GL extensions
in the lab, as it does not touch this code.

## win32u: moving window bits between surfaces no longer holds two surface locks (BINT-13, Wine branch `claude/d6-bint13`)

`dlls/win32u/dce.c` `move_window_bits_surface` (called from `apply_window_pos` when the window's surface is replaced):
it locked the old surface and then drew into the window's device context, which locks the window's current surface.
Two threads that change the same window at once (the owner thread handling the SetWindowPos that SetWindowRgn sends,
and another thread in UpdateLayeredWindow, both swapping the surface) hold each other's old surface and wait for the
other's new one: an AB-BA deadlock of the two surface mutexes, found with a stress program
(`scripts/b154-stress-probe.c`: a layered window with a backdrop, one thread UpdateLayeredWindow, one SetWindowRgn; 5
of 12 cold starts under the X11 shell hung, with unix stacks of the three threads showing `apply_window_pos` ->
`move_window_bits_surface` -> `NtGdiSetDIBitsToDeviceInternal` -> `window_surface_lock`). The change copies only the
moved rectangle (the valid rect, cx*cy*4 bytes, at most the window's size: 8 MB for a full-screen 1920x1080 window, so
on the heap; a stack buffer would only cover tiny moves) out of the old surface under its lock, unlocks, and draws
from the copy. Lock order now guaranteed in this path: at most one window surface lock per thread at a time (the old
surface's during the copy, then the device context's own while drawing), so the two-mutex cycle cannot form. If the
rectangle does not fit the bitmap, the bitmap is not 32-bit bottom-up or the copy cannot be allocated, it draws under
the old lock as before. Test: `dlls/user32/tests/win.c` `test_layered_window_threads` runs the pattern (a layered
window with a system backdrop, UpdateLayeredWindow and SetWindowRgn from two threads, the test's own thread as the
owner: with another owner it does not reproduce) and a watchdog thread reports a hang and ends the process after 40 s.
Not an upstream-reported bug; the code is Wine's own, so the change is a candidate for upstream.

## twinapi.appcore: Windows.ApplicationModel.AppInstance (BNPAD-22, Wine branch `claude/appinstance`, 2026-12-10)

`include/windows.applicationmodel.idl`: `IAppInstance`, `IAppInstanceStatics` and the `AppInstance` runtime class (and
their collection types), with a forward declaration of `Activation.IActivatedEventArgs` (the activation IDL imports
this one). `dlls/twinapi.appcore`: new `app_instance.c`; `classes.idl`, `main.c`, `Makefile.in` register it;
`core_view.c` (`launch_args_create`) and `core_application.c` (`launch_arguments`, `get_application_id`) are no longer
static, so the class makes the same launch arguments CoreApplication gives its view. On Windows the class lives in
execmodelclient.dll; this module already holds the application model's classes. Instance keys: a table per package
family in a named section of the session (`Local\WineAppInstance-<family>`, guarded by a named mutex), one key per
process, a dead process' key (or a reused process id, by creation time) dropped when the table is next read.
`RecommendedInstance` is always NULL (only the shell sets one). Without an application identity it answers as Windows
11 does (host probe): `GetActivatedEventArgs` and `FindOrRegisterInstanceForKey` STATUS_NOT_FOUND as an HRESULT, the
latter before checking the key; `GetInstances` and `Unregister` APPMODEL_ERROR_NO_APPLICATION. Not done: `GetInstances`
for a packaged process and `RedirectActivationTo` (FIXME, E_NOTIMPL). Test: twinapi.appcore `test_AppInstance` (the
unpackaged answers), 134 tests, 0 failures at 64 and 32 bits.

## ntdll, kernelbase, windows.ui.xaml: a package on the system XAML starts the XAML component early (BNPAD-23, Wine branch `claude/bnpad23-xaml-early-start`, 2026-12-10)

`dlls/ntdll/loader.c`: `loader_init` calls kernelbase's private `__wine_package_process_start` once, on the main
thread, after the process's DLLs are attached and the loader lock is released, before the entry point. `dlls/kernelbase`
(`version.c`, `kernelbase.spec`): `__wine_package_process_start` returns unless the process is packaged, a direct
dependency of its package is a WinUI 2 framework (`Microsoft.UI.Xaml.2.*`, which runs on the system XAML) and a XAML
component is installed (`HKLM\Software\Wine\Xaml` `ComponentPath`); then it calls `__wine_xaml_start_component`, a new
private export of `dlls/windows.ui.xaml` (`component.c`, the spec), which runs the component's existing one-time start.
Why: a package DLL that creates XAML objects in its static initializers (Snipping Tool's `SnippingToolUI.dll`) started
the component's .NET runtime inside DllMain, and the runtime's new threads waited for the loader lock (deadlock). Windows
has no runtime to start. Cost: none measurable on the Calculator (first window 2951 ms mean of 4 with the change, 3194
without, spread about 850 ms; the component start is the same work, 123-144 ms warm, moved earlier); a process that is
not packaged pays one token query, a packaged one without WinUI 2 also one package-record read. Limits: DLLs the
executable imports statically still attach inside `loader_init`, before the hook, so the change covers package DLLs
loaded after startup (Snipping Tool's `SnippingToolUI.dll` comes through `RoGetActivationFactory`), not a statically
imported DLL that creates XAML in its DllMain. A failed component start does not stop the process: `start_component`
logs the error and returns TRUE to `InitOnceExecuteOnce` without a factory, nothing is raised, the entry point runs,
and XAML classes then answer CLASS_E_CLASSNOTAVAILABLE as before.

## windows.ui: Windows.UI.Core.CoreCursor (BNPAD-25, Wine branch `claude/corecursor`, 2026-12-10)

`dlls/windows.ui`: new `corecursor.c` (the class and `ICoreCursorFactory`); `classes.idl`, `main.c`, `private.h`,
`Makefile.in` register it. `CreateCursor` keeps the type and id as given and makes a new object each time; a type past
`Person` becomes `Person` with id 0, as Windows 11 answers (host probe). Snipping Tool's `SnippingToolUI.dll` creates
cursors in its DllMain, so the missing class failed the DLL. Not done: the window's `PointerCursor` (stub). Test:
windows.ui `corewindow` `test_CoreCursor`, 67 tests, 0 failures at 64 and 32 bits.

## coremessaging: weak references to the dispatcher queue, its timers and controllers (BNPAD-27, Wine branch `claude/dq-timer-weakref`, 2026-12-10)

`dlls/coremessaging`: `weakref.c` and `weakref.h`, copied unchanged from `windows.ui.core.textinput`, give the queue
(`dispatcher.c`), its timers (`dispatcher.c`) and the controller (`main.c`) an `IWeakReferenceSource`; their reference
counts are the helper's strong count. Windows answers the interface for all three (host probe). Snipping Tool takes a
weak reference of a `DispatcherQueueTimer`. Test: coremessaging `test_weak_references` (resolves to the object, to
nothing once it is released), 316 tests, 0 failures at 64 and 32 bits.

## windows.ui.input.inking: InkDrawingAttributes (BNPAD-28, Wine branch `claude/inking`, 2026-12-10)

New module `dlls/windows.ui.input.inking` and header `include/windows.ui.input.inking.idl` (the drawing-attribute types
only, from the public metadata). `InkDrawingAttributes` with `IInkDrawingAttributes` to `IInkDrawingAttributes5`, its
statics (`CreateForPencil`), `InkDrawingAttributesPencilProperties` and `InkModelerAttributes`. Snipping Tool 11.2609
creates one after its Page and fails fast when activation fails. The values are kept and returned as Windows 11 does
(black-box probe): defaults (opaque black, circle, 2 x 2, fit to curve, tilt ignored, identity transform, modeler
15 ms and 26.4583), sizes, tips and opacities kept unchecked, a tip transform with a translation refused, a pencil
refusing a tip shape, a highlighter or a transform, the prediction time kept in microseconds between 0 and 20 ms, a
scaling factor or opacity below zero refused. Nothing draws ink yet; the other inking classes are not there.
`configure` and `configure.ac` list the module. Test: `windows.ui.input.inking` `inking`, 123 tests, 0 failures at 64
and 32 bits and on Windows 11.

## windows.ui: a hidden CoreWindow for a XAML Islands thread (BNPAD-26, Wine branch `claude/island-corewindow`, 2026-12-10)

`dlls/windows.ui/window.c`: new private export `WineUICreateIslandCoreWindow` (spec), for the XAML host (XamlShim's
islands start). On Windows 11 `WindowsXamlManager.InitializeForCurrentThread` gives the calling thread a CoreWindow
(host probe): `GetForCurrentThread` is null before and a window after, the same object as `Window.Current`'s
`CoreWindow`; `Bounds` 1x1, not `Visible`; its native window is a 1x1 child of the message-only window, class
`Windows.UI.Core.CoreWindow`, titled `DesktopWindowXamlSource`, `WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP`;
`Activate` only shows that native window (`Visible` stays false). The window is the view window's code with an
`island` flag (size, native window, `Activate`). Snipping Tool's canvas takes `GetForCurrentThread` without a check.
Test: windows.ui `corewindow` `test_island_window` (Wine only, skipped where the export is absent), 33 tests,
0 failures at 64 and 32 bits.

## windows.ui.input.inking: a minimal InkPresenter, InkStrokeContainer, CoreWetStrokeUpdateSource and InkPresenterRuler (BNPAD-29, Wine branch `claude/ink-presenter` 18e616ba on `claude/inking` 3fb84d62, 2026-12-10)

Four commits: 814347c7 (presenter and stroke container), bac2011f (wet strokes), dd177864 (weak references),
18e616ba (ruler). `include/windows.ui.input.inking.idl` gains `IInkPresenter` to `IInkPresenter3` and its parts
(stroke and unprocessed input, input and processing configuration, synchronizer), `InkStrokeContainer` with its
collections, `InkPoint`, `InkPresenterRuler` and the `Windows.UI.Input.Inking.Core` namespace
(`CoreWetStrokeUpdateSource` and its event arguments); `include/windows.ui.core.idl` gains `CoreInputDeviceTypes`.
Files: `container.c` (an activatable `InkStrokeContainer`; `AddStroke(NULL)`/`AddStrokes(NULL)` give `E_POINTER`
and the factory has no `IAgileObject`, as on Windows 11), `presenter.c`, `collections.c`, `ruler.c`, `weakref.c`/
`weakref.h` (geolocation's helper), `drawing.c` (`drawing_attributes_copy`). The presenter has no public class on
Windows: the XAML host creates it through the private export `WineInkCreatePresenter` (spec); XamlShim's `InkCanvas`
calls it on the first `InkPresenter` request. The presenter keeps its settings (input enabled, device types, default
attributes, stroke container, processing modes) and answers `IWeakReferenceSource` (Snipping Tool keeps a weak
reference and crashed without one); its parts are tear-offs sharing one count. `CoreWetStrokeUpdateSource.Create`
gives one source per presenter (the same object again, as on Windows) and accepts Wine presenters only. A presenter
has one ruler: a second `InkPresenterRuler` is `E_ILLEGAL_METHOD_CALL`; a new ruler is hidden, background ffe6e6e6,
foreground black, 2001.5 by 120, turned by 45 degrees, ticks and compass shown, and refuses a length or width that is
not positive (all from a Windows 11 host probe). Showing the ruler gives a FIXME: nothing draws ink or the ruler, no
input reaches the presenter. Snipping Tool 11.2609 creates all of these while its page loads. Test: `inking`, 404
tests (the 123 of `claude/inking` among them), 0 failures at 64 and 32 bits; on Windows 11 160 tests, 0 failures at
both widths (the presenter part, Wine only, is skipped there).

## shcore: GetFeatureVariant (BNPAD-26, Wine branch `claude/feature-variant` 59f558b2, 2026-12-10)

`dlls/shcore/main.c`, `shcore.spec`, `include/featurestagingapi.h` (with `GetFeatureEnabledState`): no feature is
configured, so `GetFeatureVariant` returns variant 0, payload 0 and no change notification, and leaves the last error
alone, which is what Windows 11 gives for a feature it does not know (host probe, 64 and 32 bits). Snipping Tool
11.2609 calls it (through `api-ms-win-core-featurestaging-l1-1-1`) in its page's Loading handler and aborted on the
stub. Test: shcore `test_feature_variant`, shcore 258 tests, 0 failures at 64 and 32 bits; on Windows 11 the new
checks pass (one existing `SHDeleteKey` check fails on the host, unrelated).

## Note: private copies of weakref.c (candidate for one shared copy, 2026-12-10)

Upstream Wine keeps a private `weakref.c`/`weakref.h` in each module that hands out weak references:
`geolocation`, `windows.devices.enumeration`, `windows.ui.core.textinput` and `windows.ui`. Our `coremessaging`
(BNPAD-27) and `windows.ui.input.inking` (BNPAD-29) add two more unchanged copies. One shared copy (a static
library, or a header with the implementation, as `wine/list.h` does) would remove them; nothing is planned yet.
`d3d11` (BNPAD-30) builds `coremessaging`'s copy through `PARENTSRC` instead of adding another.

## windows.media: MediaEncodingProfile and the encoding properties classes (BNPAD-26, Wine branch `claude/media-encoding-profile` 21794295, 2026-12-10)

Two commits on development 0a664ea6: 3a380841 (`include/windows.media.mediaproperties.idl` gains
`AudioEncodingQuality`, `VideoEncodingQuality`, the profile, audio and video statics and `IVideoEncodingProperties2`)
and 21794295 (`dlls/windows.media/mediaprops.c`, registration in `classes.idl` and `main.c`). Activatable:
`MediaEncodingProfile`, `AudioEncodingProperties`, `VideoEncodingProperties`, `ContainerEncodingProperties`,
`MediaPropertySet`. As on Windows, each stream keeps its values in a `MediaPropertySet` keyed by Media Foundation
attribute GUIDs: the typed properties read and write that set, `Subtype` maps names (case-insensitive, one table per
kind; a "{GUID}" string is accepted) to subtype or container GUIDs, and `FrameRate`/`PixelAspectRatio` return a new
`MediaRatio` view each time. A new profile holds empty audio, video and container streams; it keeps copies of the
streams it is given and hands out the same copy. `CreateMp4`, `CreateHevc`, `CreateM4a` and `CreateMp3` use the
Windows presets for each quality (sizes, bitrates, frame rates, aspect ratios, audio); `CreateAac`, `CreateAacAdts`,
`CreateMp3`, `CreatePcm`, `CreateWma`, `CreateAlac`, `CreateFlac`, `CreateH264`, `CreateMpeg2`, `CreateHevc` and
`CreateUncompressed` build the streams Windows builds, without the codec user data. Stubs: the WMA, WMV, WAV, AVI,
ALAC and FLAC profiles, `CreateFromFileAsync`/`CreateFromStreamAsync`, `IMediaEncodingProfile2`/`3` and
`MediaPropertySet.GetView`. Only the profile's factory is agile, as on Windows. All values come from Windows 11 host
probes. Snipping Tool 11.2609 activates `MediaEncodingProfile` while it builds its first window. Test: windows.media
`mediaprops`, 911 tests, 0 failures at 64 and 32 bits; on Windows 11 915 tests, 0 failures at both widths.

## winex11.drv: the X clock offset corrects forward by any amount up to half the 32-bit range (B266, Wine branch `claude/d6-b266`)

`dlls/winex11.drv/event.c` (`EVENT_x11_time_to_win32_time`): the offset between the X server's time and
`GetTickCount` is learned from a process's first X event with a time and was corrected only for events less than 10 s
in the future (the old clock-wrap guard). A process whose first event was handled 10 s or more after it happened (the
shell at boot) kept the skew for its life: its message times ran ahead of `GetTickCount` by the lateness, and its
X timestamps (focus requests outside a virtual desktop, `_NET_ACTIVE_WINDOW`) ran behind. B178 was one result. The
future test is now the signed difference, `(LONG)(ret - now) > 0`: a forward correction of any size up to half the
range is accepted, and a real wrap of the X time (every 49.7 days) lands in the upper half and is left alone.
Evidence: `scripts/b266-time-probe.c` / `.sh` (a window that does not pump for 20 s, a click meanwhile as the first
event, then three clicks): message time minus tick was +16.25 s before and about 0 after, 64-bit and 32-bit. Not an
upstream-reported bug; the code is Wine's own, so the change is a candidate for upstream.

Residual risk of B266's change: the old 10 s limit also kept one bogus far-future timestamp out (for example an
extension event whose time base is not the core protocol's). Now a single such event moves the offset forward for the
rest of the process, and later events then read as late. No such source was seen: the callers (`keyboard.c`,
`mouse.c` including its XInput2 events, and `wintab.c`) pass the `time` field of key, button, motion, device and
proximity events, all of which carry the X server's timestamp.

## winex11.drv: a BadWindow from a GetProperty on a window destroyed meanwhile is ignored (B154, Wine branch `claude/b154-badwindow`)

`dlls/winex11.drv/x11drv_main.c` (`ignore_error`): `X_GetProperty` joins `X_SetInputFocus`, `X_ChangeWindowAttributes`,
`X_ConfigureWindow` and `X_SendEvent` in the list whose BadMatch/BadWindow errors are ignored. The PropertyNotify
handlers in `event.c` (WM_STATE, _XEMBED_INFO, _NET_WM_STATE, _MOTIF_WM_HINTS) read the property of the event's window;
another thread may have destroyed the X window by then, and the unhandled BadWindow ("X Error of failed request:
BadWindow, Major opcode 20 (X_GetProperty)") ended the process. A failed read already meant "no property" at every
caller. Seen in `scripts/b154-stress-probe.c` (about half the runs) and in `user32:win`'s MDI part (an abort after
about 19 tests, i386 or x86_64, in some runs). After: 6 of 6 stress runs finish, and `user32:win` ran 5 times at each
width with no abort and the usual 2 failures. Not an upstream-reported bug; the change is a candidate for upstream.

## dxgi, d3d11: a texture opened from a legacy handle shares it again under the original handle (B262, Wine branch `claude/d6-b262`)

`include/wine/d3dkmt_desc.h` (`struct wine_dxgi_shared_data` gains `kmt_global` and `kmt_keyed_mutex_global`),
`dlls/d3d11/device.c` (the legacy `OpenSharedResource` passes the handle it was given and the keyed mutex's global
handle from the description to `d3d11_device_open_shared_texture2d`; the NT path passes none) and
`dlls/dxgi/resource.c` (the private-data setter and getter carry both). `GetSharedHandle` on an opened texture used to
find no global handle and create a new allocation naming its own, non-existent `WineSharedTex_<pid>_<seq>` mapping, so
a third device opened it without error and never saw a frame; it now returns the handle the texture was opened with.
Test: `dlls/d3d11/tests/d3d11.c` `test_shared_handle_reshare` (same handle, third device sees the producer's frames;
before: a different handle and colour 0 in every frame). d3d11 0 failures at both widths, d3d10core 0, dxgi unchanged
(35 under Xvfb). The Windows expectation (the original handle) is from the B262 row, not checked on Windows.

## d3d11: CreateDirect3D11DeviceFromDXGIDevice and CreateDirect3D11SurfaceFromDXGISurface (BNPAD-30 step 1, Wine branch `claude/d3d11-winrt-interop` 534f3dba, 2026-12-11)

New `dlls/d3d11/winrt.c`, two exports in `d3d11.spec`, `combase` as a delay import (so a Direct3D 11 process that
does not call these exports never loads it; d3d11 has no attach code) and `weakref.c` built from `../coremessaging`
(`PARENTSRC`). Stock header change: `include/windows.graphics.directx.direct3d11.interop.idl` now declares both
functions `[local] __stdcall`; upstream's declaration has no calling convention, so 32-bit callers did not link. The wrappers (`IDirect3DDevice`, `IDirect3DSurface`) behave
as Windows 11 does in host probes: one reference on the DXGI object, agile (free-threaded marshaler), a weak reference
source, `IClosable` (closing drops the reference; afterwards `Trim`, `Description` and `GetInterface` return
`RO_E_CLOSED` and leave the out pointer alone), `IDirect3DDxgiInterfaceAccess.GetInterface` as a QueryInterface on the
DXGI object, three IIDs, BaseTrust. Any interface of the device or texture is accepted; a texture array is not one
surface (E_INVALIDARG). `Windows.Graphics.Capture` (step 2) and Snipping Tool's recording use these exports. Test:
d3d11 `winrt`, 88 tests, 0 failures at 64 and 32 bits; on Windows 11 88 tests, 0 failures at both widths.

## graphicscapture: GraphicsCaptureItem, Direct3D11CaptureFramePool, GraphicsCaptureSession, GraphicsCaptureAccess (BNPAD-30 step 2, Wine branch `claude/graphicscapture` 8d394185, 2026-12-11)

Upstream `graphicscapture` had only `GraphicsCaptureSession.IsSupported`. New `item.c`, `pool.c`, `access.c`,
`events.c`, `source.c`; `session.c` gains the session object; `main.c` and `classes.idl` register the four classes;
`weakref.c` is built from `../coremessaging` (`PARENTSRC`); imports `combase user32 d3d11`, delay import `dwmapi`.
Stock header change: `include/windows.graphics.capture.idl` imports `windows.security.authorization.appcapabilityaccess.idl`
(upstream had it commented out) and adds `GraphicsCaptureAccessKind`, `IGraphicsCaptureAccessStatics` and the static
class `GraphicsCaptureAccess` (shapes from the system's WinRT metadata). The upstream test file drops its `initguid.h`
include; the new `capture.c` test defines the GUIDs for both.

Behaviour, all from black-box probes on Windows 11 (`C:\Excluded\capprobe`, results kept there):
- Items: `CreateForWindow` takes a visible top-level window (the desktop window, tool, owned and minimized windows too)
  and rejects a child, a hidden window or a bad handle with E_INVALIDARG; `CreateForMonitor(NULL)` is the primary
  monitor. A window item's size is its visible frame (DWM extended frame bounds, else the window rectangle) and its
  name the current title, both read each time; a monitor's name is "Display n". Items are agile, give weak references
  and have no `IClosable`. `Closed` is raised when the window is destroyed, with or without a session; Windows takes
  about 10 ms, here one thread checks the watched windows every 100 ms, and only while some item has a Closed handler.
- Frame pools: formats B8G8R8A8, R8G8B8A8 and R16G16B16A16Float only; a size of 0 or less, or 100 buffers, is
  E_INVALIDARG (0 and negative counts are taken: one buffer). At most the pool's buffers are out (queued or held);
  while they all are, frames are dropped. Each buffer is a texture of the pool's size and format on the caller's
  device (Windows also marks it shared with an NT handle; not done here), reused once its frame is closed. `Create`
  raises `FrameArrived` on the creating thread's dispatcher queue, and not at all when that thread has none;
  `CreateFreeThreaded` raises it on the capture thread; `DispatcherQueue` reads NULL. One session per pool (then
  E_UNEXPECTED). After `Close`, `TryGetNextFrame` and `CreateCaptureSession` return RO_E_CLOSED.
- Frames: `Surface` is the same object each time and stays usable after the frame is closed; after `Close`,
  `ContentSize` and `Surface` return RO_E_CLOSED.
- Sessions: `IsCursorCaptureEnabled` and `IsBorderRequired` start TRUE and keep what the program sets; `StartCapture`
  may be called again, and after `Close` returns RO_E_CLOSED.
- Privacy and permission: `GraphicsCaptureAccess.RequestAccessAsync` answers Allowed for every caller and both kinds,
  completed when the call returns, as Windows answers a desktop program; under Wine any process can already read the
  screen with BitBlt, so this grants nothing new. No capture border is drawn: `IsBorderRequired` is kept and readable,
  and FALSE is accepted, but nothing claims a border is shown. An unknown kind is E_INVALIDARG (Windows ends the
  process).

No pixel source yet (`source.c`): a started session delivers no frames and `IsSupported` stays FALSE until step 3.
Test: graphicscapture `capture`, 117 tests, 0 failures at 64 and 32 bits; on Windows 11 117 tests, 0 failures at both
widths; upstream's `graphicscapture` test unchanged (11 tests, its one todo).

## graphicscapture: GDI pixel source, IsSupported TRUE (BNPAD-30 step 3, Wine branch `claude/graphicscapture-source` 583ef2ca, 2026-12-11)

On top of step 2 (8d394185), two commits (a7a6415b, 583ef2ca). `source.c` is now a pixel source: one thread per
started session copies the item's pixels with BitBlt, compares them with its last copy (one `memcmp`), and makes a
frame only when they changed. It looks every 33 ms (up to 30 frames a second) while the picture changes and every
200 ms once it has been still for a second.
- A monitor's frame is the screen DC. Checked on a full WineExplorer runtime (wexgpo2, WE-prefetch build with these
  DLLs as native, Xvfb with Composite) with the shell and Notepad running, desktop composition off and on (dwm.exe
  composing): the frame, `GetPixel` on the screen DC and the X root agree at the taskbar, the desktop and Notepad, and
  the whole 1280x800 frame differs from the X root in 0 pixels in both modes.
- A window's frame is its window DC, with the part of the window that is visible on the screen taken from the screen
  DC (`GetRandomRgn(SYSRGN)` as the clip): OpenGL, Vulkan and DirectComposition content is only there without
  composition, and with it the screen holds the window as composed.
- With composition on, a DirectComposition window's content is not on the screen at all (BNPAD-31), so frames do not
  have it either; the test's two pixel checks for it are todo_wine while the screen does not show it.
- Idle cost, measured under the exclusive timing lock on wexgpo2: an idle 1280x800 monitor session took 240 ms of CPU
  in 10 s without composition and 150 ms with it (1.5-2.4% of one core); the few frames came from the caret and the
  tray clock.
- The proper source, for X11 with composition and for Wayland, is the compositor's own output (the DWM's composed
  frame, or screencopy from winewayland/wexcomp); the GDI source is what is there now (`KNOWN_BUGS` BNPAD-30).
- Each frame is a new texture made with its pixels as initial data, so the capture thread never uses the program's
  immediate context; Windows reuses its textures, which no program can rely on. R16G16B16A16Float frames are linear
  (sRGB decoded), as on Windows. The time is the performance counter in 100 ns units (Windows' runs up to ~14 ms
  ahead of it).
- Correction to step 2, from this step's test on Windows: a pool from `Create` on a thread without a dispatcher queue
  does raise `FrameArrived`, through that thread's messages (only while it pumps them); here a message-only window of
  that thread, one message pending at a time. The step 2 probe had waited without pumping.
- No cursor and no border are drawn; the session's `IsCursorCaptureEnabled` is kept but not used yet.
- `claude/graphicscapture-weakref` 35e485f1 (on 583ef2ca, the branch batched): frame pools, frames and sessions answer `IWeakReferenceSource`, as on Windows (host test); Snipping Tool takes a weak reference to its pool and crashed on the null result.
Imports gain `gdi32`. Tests: `capture` 316/312 tests (x86_64 adds the interactive-only idle measurement), 0 failures,
at both widths, with composition off and on, in the U1 lab tree and on the wexgpo2 runtime (2 todo with composition on,
BNPAD-31); 312 tests, 0 failures on Windows 11 at both widths. New checks: frames in the three formats (pixel values,
content size, texture shape and device, surface identity, closed frames), timestamps, the FrameArrived thread for both
pool kinds, a monitor frame, and a window whose only content is a DirectComposition visual, captured as a window and
as a monitor. Upstream's `graphicscapture` test loses its one todo (`IsSupported`).

## windows.graphics: SoftwareBitmap and SoftwareBitmapNativeFactory; windowscodecs: alpha and gray as Windows (BNPAD-32 step 1, Wine branch `claude/software-bitmap` a4f1e263, 2026-12-11)

On `development` ba63d09f, two commits. Clean room: public metadata and black-box host probes; Windows' DLLs were not
read.
- 44bc744e, windowscodecs (stock change): Windows' `SoftwareBitmap.Convert` gives what its WIC format converter gives,
  byte for byte, so `SoftwareBitmap` converts through WIC and Wine's converter now matches Windows (checked over every
  input on the host). Unpremultiply is a 16.16 reciprocal of the alpha, truncated and capped at 255, alpha 0 keeping
  the value; PBGRA to 32bppBGR undoes premultiplied alpha and keeps the alpha byte; 8bppGray from BGR/BGRA/PBGRA is the
  Rec. 709 luminance of the sRGB-decoded colour, encoded with 255 measured thresholds and 10 measured ties (Windows'
  encoder is not the exact sRGB curve), which matches all 16777216 colours; a premultiplied source is unpremultiplied
  first. `regsvr.c` registers 64bppRGB, so `CreateBitmap` accepts it. Wine's converter, bitmap and info tests pass
  unchanged.
- a4f1e263, windows.graphics: `Windows.Graphics.Imaging.SoftwareBitmap` (factory and statics) and
  `CLSID_SoftwareBitmapNativeFactory` (new `native.idl`, `DllGetClassObject`, `DllRegisterServer`). A SoftwareBitmap
  is a WIC bitmap, as on Windows: `GetData` gives it, `CreateFromWICBitmap` wraps the caller's bitmap without copying,
  `LockBuffer` is a WIC lock (shared reads, everything else exclusive, refused with E_ACCESSDENIED) that lasts until the
  BitmapBuffer and its references are closed or released. Copy, CopyTo, read-only views, Close, DPI and weak
  references follow the host. New headers `include/memorybuffer.idl` (IMemoryBufferByteAccess) and
  `include/windows.graphics.imaging.interop.idl` (ISoftwareBitmapNative, ISoftwareBitmapNativeFactory and the CLSID).
- Not done (E_NOTIMPL, todo_wine): NV12, YUY2 and P010 bitmaps, which the host makes and converts to; Convert to
  Gray16 (no WIC converter); `CreateFromMF2DBuffer2` and the surface copies. Neither Snipping Tool nor the OCR path
  uses them.
Tests: windows.graphics `imaging` 782 tests, 0 failures on Windows 11 at both widths; 684 tests, 0 failures, 7 todo in
the U1 lab tree at both widths (the 16777216-colour gray check, the premultiply and unpremultiply grids over every value
and alpha, locks, views, Copy/CopyTo/Close, the native factory's formats and memory sharing, DPI).
- Batch 1211 (graphics change: 44bc744e changes WIC's converter output for every WIC user), with
  `claude/software-bitmap-notes` 3af23614 on top: the comment above `gray_thresholds` says how the table was measured.
  The full 16777216-colour gray check takes about 0.5 s per width in the lab (the whole `imaging` test), so it stays in
  the default run.

Regenerating the gray table (black box; no data dump is kept in the repository):
1. On a Windows host, build a test program that fills a Bgra8 `SoftwareBitmap` (Ignore alpha, 4096x4096) so that
   pixel i holds blue = i & 255, green = (i >> 8) & 255, red = i >> 16, alpha 255. Convert it to Gray8 with
   `SoftwareBitmap.Convert` and save the 16777216 output bytes outside the repository. (The same program can check that
   WIC's `IWICFormatConverter` from 32bppBGR, 32bppBGRA and 32bppPBGRA to 8bppGray gives the same bytes.)
2. For each colour, compute the linear luminance in double precision exactly as `bgr_to_gray8` does: decode each
   channel with the sRGB curve (v / 12.92 at v <= 0.04045, else ((v + 0.055) / 1.055) ^ 2.4, v = c / 255), then
   0.2126 R + 0.7152 G + 0.0722 B.
3. For k = 0..254, take the largest luminance whose output is k and the smallest whose output is k + 1 (ignoring the
   few colours that break the order). The threshold is a value between them, written with the fewest significant
   digits (6 to 17) that stay strictly between the nearest luminances on either side.
4. Look up every colour in the table (binary search, `>=` moves up a step) and compare with the saved output. The
   colours that differ are the ties: their luminance is within float rounding of a threshold and Windows puts them one
   step lower. On 2026-12-11 (Windows 11 10.0.26300) there were 10, listed in `gray_ties`; with them, 0 of 16777216
   differ.

## win32u: a window that loses its caption loses the theme's frame region (BNPAD-33, Wine branch `claude/bnpad33-theme-region` e58da621, 2026-12-11)

WineExplorer's uxtheme gives a captioned top-level a window region of its own for the themed frame's shape
(`nc_update_region`/`nc_update_modern_region` in `dlls/uxtheme/window.c`, marked by the window property
`__wine_theme_frame_region`), and renews it only while it draws that frame: win32u's `nc_paint` asks it to draw only
for windows with `WS_CAPTION`. A window that lost its caption kept the old frame's region, so it stayed clipped to the
size it had then (found by the UWP agent: Uno's 1024x640 top-level, made into Snipping Tool's 1280x800 capture
overlay, stayed clipped to 1024x640; GetWindowRgn gave 0,0-1024,640). The same would hit a program that removes its
caption and goes full screen.

`dlls/win32u/window.c` `drop_theme_frame_region`, called from `set_window_long_internal` after a GWL_STYLE change that
takes `WS_CAPTION` away: if the window carries the theme's ownership property (and the theme is not in the middle of
setting a region itself), the property goes, and the region goes from the server (`set_window_region`) and the driver
(`pSetWindowRgn`). It does this without the SetWindowPos that NtUserSetWindowRgn makes, because Windows sends no
message here: a first version through NtUserSetWindowRgn gave user32's `win` test ten extra
WM_WINDOWPOSCHANGED/WM_NCCALCSIZE rounds. The application's own SetWindowPos after the style change (SWP_FRAMECHANGED,
a move or a resize) brings the visible region and the frame up to date. A region the application set itself
(`__wine_app_frame_region`, or any region uxtheme does not own) is never touched.

Test: uxtheme `ncframe` `test_caption_removed_drops_theme_region` (a captioned window gets the theme's region; it is
gone after the caption is removed and the window resized; it is back with the caption; an application's region
survives losing the caption; on Windows the frame has no window region and the test skips). Measured on the batch 1210
build, both widths: the test fails without the call (`ncframe.c:332`, region type 2) and passes with it, with
DwmFrameEffects 0 and 1; user32 `win` and `msg` the same counts and failures as before, line by line (with
WINETEST_REPORT_SUCCESS); uxtheme `system` 0 failures. XamlShim 0.3.9 works around the bug for its island host
(`SetWindowRgn(NULL)` in Attach); the workaround stays and is harmless.

## windows.ui: the Compositor's factory refuses interfaces it does not have (Wine branch `claude/compositor-factory-qi` 274647b3, 2026-12-12)

`dlls/windows.ui/compositor_stub.c` `factory_QueryInterface`: the factory of `Windows.UI.Composition.Compositor` still
came from the Windows App SDK experiment's logging stub, which answered any interface beyond IUnknown, IInspectable,
IAgileObject and IActivationFactory with S_OK and a stub object whose own QueryInterface answers every interface with
itself. The instances have been real objects since the minimal system compositor (`composition.c`), and the factory
has no statics, so it now returns E_NOINTERFACE (with a FIXME) like any other factory. Found by the UWP agent: XamlShim
checks objects it is handed for its own private interface and got the stub back. `WindowsUdk.Foundation.Metadata.ApiInformation`'s
stub, which only the Windows App Runtime's `dcompi.dll` asks for, is unchanged.

Test: windows.ui `compositor` (the factory refuses ICompositionTarget and ICompositor). Without the change 3 failures;
with it, 64- and 32-bit, 55 tests, 0 failures; Windows 11 26300 (64/32): 15 tests, 0 failures.

## wined3d, win32u, dxgi: a DwmAlpha top-level target on the screen (2026-12-12)

Wine `claude/bnpad31-dwmalpha-toplevel` (33769bdf, and 5428b66c with the comment on the settle delay; BNPAD-31, BINT-14). `dlls/wined3d/swapchain.c`,
`wined3d_private.h`, `wined3d.spec`, `include/wine/wined3d.h`, `include/wine/dcomp_underlay.h`, `dlls/win32u/window.c`,
`dlls/dxgi/swapchain.c`, `dlls/dxgi/factory.c`, `dlls/dxgi/dxgi_private.h`, tests in `dlls/dcomp/tests/dcomp.c` and
`dlls/graphicscapture/tests/capture.c`.

A top-level `WS_EX_NOREDIRECTIONBITMAP` DirectComposition target with `__wine_dwm_alpha` (the P7b glass sheet, `DwmAlpha`)
was not on the screen on Xvfb: black or white at its centre, with or without the composing shell (`DwmAlpha` alone is
enough). Three causes added up:

- (a) winex11 keeps such a window's GL client window offscreen, and win32u's `present_client_surfaces` blitted that
  never-rendered surface over the window (black, alpha 0) after every present and every flush.
- (b) The window's own GDI painting (a class's background, `WM_PAINT`) landed on the same window surface as the
  composition's GDI present, and the later write won; nothing drew the composition again.
- (c) The swapchain's pixel format on the top-level makes the server's surface region (`get_surface_region`) leave out the
  client area, so everything GDI wrote into the window, the composition's own present included, was clipped away before
  `XPutImage` (the surface held `ff00ff00`, the X window stayed white).

What changed:

- wined3d: the present path sets `__wine_dcomp_gdi_present` (`WINE_DCOMP_GDI_PRESENT_PROP`) on a window it presents through
  GDI, before the first draw, and removes it when another path presents or the swapchain goes. The last composition is kept
  (`dcomp_gdi_bits`, under `dcomp_gdi_cs`, freed in cleanup). New export `wined3d_swapchain_repaint_gdi`: any thread, no
  device or context, draws the kept copy at 0,0 with its own size and pitch (never stretched, never read past the copy),
  FALSE when the window is not GDI-presented.
- win32u: `present_client_surfaces` skips a marked window (its offscreen surface was never rendered to) and
  `update_surface_region` clips a marked window by its shape only, so the window surface reaches the screen. A window that
  renders GL into its own drawable is never marked and keeps its blit (dcomp `test_dwm_alpha_gl`).
- dxgi: the repaint sink asks `PresentClientSurfaces` first (which fixes the region of a marked window), then
  `wined3d_swapchain_repaint_gdi`, else the old paths. After a repaint the sink peeks the message queue once so the
  surface is flushed while its mark is still set (otherwise the idle flush came after it and asked for a repaint for ever),
  and a GDI repaint arms one settle repaint 25 ms later. That is only for the flush the repaint itself swallowed: the sink's
  flush can carry the application's own paint, and a flush cannot tell the two apart. Later paints are flushed by their own
  thread and request their own repaint (the dcomp test paints again at 100 ms and ends green). The number is a delay, not a
  bound on when the application paints: do not raise it to catch later paints.

Tests: graphicscapture `test_dcomp_window` (composition on and off): the screen pixel is checked and polled up to 3 s, the
two `todo_wine_if` pixel checks are plain checks. dcomp `test_dwm_alpha_toplevel` (surface and swap chain, `__wine_dwm_alpha`
set, a late repaint) and `test_dwm_alpha_gl`.

Verification (wexbuild, Xvfb :95/:97, a fresh prefix per module, `WINEDEBUG=-all`; probe and graphicscapture/dcomp at b98db030,
the rest at 9408cba8 and rerun by the batch): centre pixel green for surface and swap chain, class `static` and a class
that paints nothing, `DwmAlpha` alone and all three values (before: black or white). graphicscapture capture composition off
318 (i386) and 316 (x86_64) tests, composition on 316 and 316, 0 failures. dcomp 0 failures at both widths. x11fx
(`x11-effects-compare.sh`, saved on the baseline): 0 pixels differ. user32:win 2 failures and user32:msg 188 failures, dxgi
67 failures, identical to the baseline at both widths. Flash (375 forced repaints at 8 ms, then three resizes, the centre
sampled every ~40 us): not green in 3.2 % of the samples, longest run 5.5 ms (surface) and 2.9 ms (swap chain).

## dxgi, wined3d: the repaint of a composition target presents on dxgi's thread too (2026-12-12)

Wine branch `claude/bint15-helper-repaint` (batch 1216), on development 3d083d95. Fixes BINT-15 and the `todo_wine` of BNPAD-16.

Cause: the first present of a composition target's GL client window can land before that window is exposed, and its content is
lost; the Expose asks the target's repaint sink for a repaint, but the sink lives on dxgi's helper thread and
`dcomp_swapchain_repaint` skipped the clear-only present there (`!dcomp_window_on_helper_thread`, added in 7c95637d: the device's
immediate context must not be used from another thread). When the application never presents a second time (a static popup, a
snapshot), nothing drew the scene again and the window stayed black. A race: green only when the first present landed after the
Expose.

dxgi (`dlls/dxgi/swapchain.c`, `factory.c`, `dxgi_private.h`): `dcomp_swapchain_repaint` presents on any thread and
`dcomp_window_on_helper_thread` is removed with its last caller. This relaxes the guard of 7c95637d; the reason it gave does not
apply to this call: a clear-only `wined3d_swapchain_present` takes the wined3d mutex and hands the composition to the command
stream; it touches nothing of the device's immediate context nor of Present's state (`present_lock`, the present history), and
Commit already makes the same call (`dcomp_binding_activate_scene`). Lock order is that of Present and Commit:
`dcomp_binding_lock`, then the wined3d mutex; the repaint never takes `present_lock`. The repaint holds a reference on the
swapchain and re-checks the target and sink property under the binding lock, as before. When the present reports
`WINED3DOK_PRESENT_BUSY` the repaint posts `WM_WINE_DCOMP_REPAINT` to the sink again.

wined3d (`dlls/wined3d/swapchain.c`, `include/wine/wined3d.h`): a private present flag `WINED3D_PRESENT_TRY_WAIT`, set only by
that repaint. `wined3d_swapchain_present` waits for a slot of the frame latency at most `WINED3D_PRESENT_TRY_WAIT_MS` (100 ms; a
wait for a slot of the command stream, not a delay before painting) and then returns `WINED3DOK_PRESENT_BUSY` having submitted
and taken nothing; every other caller still waits without a bound. The bound is because the repaint runs on a thread shared by
every composition window: an unbounded wait for the command stream there would hold up every other window's repaint, and would
deadlock if a present the command stream is waiting on needed that thread's windows. A timed-out request is posted again, so it
is never dropped, and the burst is coalesced as for any other request.

Tests: `dcomp` `test_plain_toplevel`: the second popup on a reused device is a plain check (it was a flaky check, black in 15 of
16 runs before); `test_surface_snapshots`: the `todo_wine` on the first repaint after the first composition is removed.

Verification (wexbuild, Xvfb :95, fresh prefix, `WINEDEBUG=-all`; the lab clone had the BNPAD-31 files of fedce57a, the dcomp
test only): dcomp 20 runs per width (i386 and x86_64), every run printed its three summary lines; second popup green in 40 of 40
(baseline without the change: the plain check failed in 10 of 10); the only failure in those runs was the old `todo_wine`
passing, removed afterwards: with the final test, 5 runs per width, every run printed its three summary lines (the dcomp process
4413 to 4534 tests, 3 todo, 0 flaky, 0 failures). All four popup checks of `test_plain_toplevel` (the 2939 'fresh device' check
included, which failed once black in batch 1214) passed in all of them; that check did not fail in the 10 baseline runs either,
so its fix is by the mechanism, not shown by a before and after. The try-wait of the repaint, timed over 10 runs per width (about 30
waits per run): 0 timeouts, longest wait 10.5 ms. Forced timeout (lab only: the first three waits of a process report a timeout,
three runs): the repaint was posted again at each (6 traces, 3 in each of two processes) and the popup was green. Repaint counts
per run 39 to 257, the same as without the change (31 to 213): the long bursts belong to the GDI-presented DwmAlpha windows
and are BINT-16, not this change.

## advapi32: GetEffectiveRightsFromAcl computed from the ACL (BWO-3, Wine branch `claude/wo-effective-rights` 14a57bd3, 2026-12-12)

`dlls/advapi32/security.c`: `GetEffectiveRightsFromAclA/W` were stubs that answered `STANDARD_RIGHTS_ALL |
SPECIFIC_RIGHTS_ALL` (0x1fffff) for any ACL and trustee. They now compute the rights from the ACL, by the rules
measured on Windows 11 26300 at both widths (`scripts/probe-effective-rights.c`,
`docs/probe-results/host-win11-effective-rights-{64,32}.txt`):

- the ACEs that count are the trustee's own, Everyone's, and those of the local groups the account is a direct member of
  (`NetUserGetLocalGroups`, netapi32 loaded on demand); not Authenticated Users, Interactive, Users through them, or
  CREATOR OWNER;
- deny ACEs remove only what no earlier ACE allowed; an explicit deny after an explicit allow, or an explicit ACE after
  an inherited one, is `ERROR_INVALID_ACL`; inherit-only ACEs and generic bits do not count;
- an object ACE is `ERROR_UNKNOWN_PROPERTY`; a NULL ACL gives 0x3ffffff; a name trustee is looked up
  (`CURRENT_USER` is the token's user; an unknown name gives 1332).

Not modelled: Windows' A variant also answers 1332 for a SID trustee with no account name and no ACE of its own (the W
variant answers 0); here A converts the trustee and calls W.

Test: advapi32 `security` (`test_GetEffectiveRightsFromAcl`, 20 SID rows, name rows, an object ACE built by hand because
`RtlAddAccessAllowedObjectAce` is a stub, the NULL ACL). Wine (wexgpo2, WE 57a73510 + development 3d083d95, as root):
64- and 32-bit, no failure in the new test; the 4 other failures (`security.c:4133-4185`, a file opened through an
empty DACL) come from running as root and are in code that does not call the function (as a normal user those lines
pass and other environment-dependent file-security lines fail instead). Windows 11 26300, 64/32: the new test passes.

## server: PS_PROTECTION bytes validated before admission (B238 follow-up, BWO-4, Wine branch `claude/wo-bd-fixes` 4bb6ed1d, 2026-12-12)

`server/protection.c` `protection_for_new_process()`: a requested protection byte is checked against the ten
`PROTECTION_LEVEL_*` bytes (0x12, 0x21, 0x31, 0x41, 0x51, 0x52, 0x61, 0x62, 0x72, 0x81) before anything else; any other
byte is `STATUS_INVALID_PARAMETER` (87), as on Windows. Before, any byte with type PPL/PP and a signer in range was
taken, so 0x11, 0x22, 0x32, 0x42, 0x71 and 0x82 got 577 where Windows gives 87. Shipped and lab
(`-DWEX_B238_PP_LAB_TEST`) builds validate the same way; valid levels still get 577 in a shipped build. A follow-up of
B238 WO-2 (the server core above).

Test: ntdll `thread` (`test_NtCreateUserProcess_protection`: nine refused bytes give `STATUS_INVALID_PARAMETER`, three
valid ones `STATUS_INVALID_IMAGE_HASH`). Wine (wexgpo2, WE 57a73510 + 3d083d95), 64- and 32-bit: 0 failures; Windows 11
26300, 64/32: 71 tests, 0 failures. Lab matrix in session 0 at both widths: `docs/PROTECTED_PROCESSES_WO2.md`, "WO-D".

## windows.ui.input.inking and windows.ui: Snipping Tool's pen inks (BNPAD-35, Wine branch `claude/ink-stroke-builder` 36578b59 on batch 1214's Wine 3d083d95, 2026-12-12)

Seven commits.

- bc2fdbfa (`windows.ui.input.inking`): `CoreInkIndependentInputSource`, a part of the presenter (the same object again
  for the same presenter), and `InkD2DRenderer`, a COM class (new header `include/inkrenderer.idl`, listed in
  `include/Makefile.in`: a tree needs one clean configure). `Draw` refuses a missing argument with `E_POINTER`, as
  Windows 11 does.
- 1e8b2c28 (`windows.ui.input.inking`): `InkStrokeBuilder` and `InkPoint`. Strokes are made from points
  (`CreateStroke`, `CreateStrokeFromInkPoints` with a transform and times) and from pointer points (`BeginStroke`,
  `AppendToStroke`, `EndStroke`). A stroke keeps a copy of its drawing attributes, its points and its transform. Its
  rendering segments, bounds and ids follow Windows 11 (black-box probe): the cubic Beziers of the points' B-spline when
  fitted to a curve, else the points; the bounds grow by half the pen, scaled by pressure. `InkD2DRenderer` draws them on
  a Direct2D target in the stroke's colour and width, round or square by tip, half opacity for a highlighter.
- c7f893b3 (`windows.ui`, stock): `CoreWindow.PointerCursor` is an arrow cursor until the program sets one and keeps what
  it is set to, NULL included (the stub returned NULL with S_OK; Snipping Tool's crop handles read the cursor back and
  crashed). `Windows.UI.Input.PointerPoint` gets its statics (`classes.idl`, `main.c`, `pointer.c`): `GetCurrentPoint`
  and `GetCurrentPointTransformed` read the pointer with `GetPointerInfo`; a pointer without information is
  `E_INVALIDARG` and leaves the out pointer as it was (Windows 11 probe). The intermediate points are FIXME stubs.
  Pointer events' `PointerDevice` tells a pen or touch from a mouse.
- b4a9843a (`windows.ui.input.inking`): the presenter inks. The XAML host gives an InkCanvas's pointer input to its
  presenter through a new private export, `WineInkPresenterInput` (spec; press, move, release, cancel). With input
  enabled, the device type allowed and the mode inking, the presenter raises the wet stroke source's events as the
  stroke grows (a handler may change the new points, complete or cancel the stroke), then makes the stroke with a copy of
  the attributes, its start time and duration, keeps it for the synchronizer under custom drying or adds it to the
  container, and raises `StrokesCollected`. `BeginDry` gives out the strokes collected since the last one, `EndDry`
  lets them go. New: a mutable vector (`collections.c`), the wet stroke update and strokes collected arguments.
- 0663348f (review): a press of another pointer during a stroke (a palm under the pen) is not taken; a press of the
  same pointer (its release lost) cancels the old stroke (`WetStrokeCanceled`) and starts a new one. The presenter is
  held while its handlers run; the stroke's times are set outside its lock; a failed `WetStrokeCompleted` ends the
  stroke; `BeginDry` while drying gives NULL; the renderer passes failures other than a foreign stroke up.
- 4cdde9bb and 36578b59: `presenter.c` and `pointer.c` end with a newline.

XamlShim 0.3.12 (uno-uwp `wex/snip-editor-canvas` 3cf2811ddc) is the other half: its InkCanvas takes a press over the
canvas before XAML hit testing, as Windows' independent input does, so the layers above (Snipping Tool's crop layer)
do not take the pen, and draws the wet stroke.

Tests: `windows.ui.input.inking` `inking` 748 tests, 0 failures at 64 and 32 bits; on Windows 11 405 tests, 0
failures at both widths (the presenter and its input, Wine only, are skipped). windows.ui `corewindow` 42 tests, 0
failures at both widths; on Windows 11 16 tests, 0 failures (the island part is skipped). Lab (U1 guest, s1184 tree
with this branch): Snipping Tool 11.2609, pen tool, a mouse stroke across the snip in the editor is drawn, kept after
release (`StrokesCollected`, `BeginDry`, `InkD2DRenderer.Draw`, `EndDry`), no crash.

## dxgi, win32u: the window's own surface is flushed while a GDI repaint holds the repainting mark (2026-12-12)

Wine branch `claude/bint16-gdi-repaint-flush` (batch 1218), on the BINT-15 change 0192e6690f8 (the two touch the same lines of
`dcomp_swapchain_repaint`). Fixes BINT-16, a loop that BNPAD-31
(33769bdf) introduced in the repaint sink and that B197's repainting mark was meant to prevent.

Cause: a repaint that draws through GDI (`wined3d_swapchain_repaint_gdi`) leaves the window surface dirty.
`dcomp_handle_repaint` flushed it with a message peek while the repainting mark was set, but the peek is a non-idle flush
(`flush_window_surfaces(FALSE)`), which does nothing until 50 ms after the thread's last idle, and dxgi's repaint thread has
just been idle between two repaints. The dirty surface was then flushed by the next idle flush, after the mark had been
removed, and `window_surface_flush` asked the sink for another repaint: about one repaint per millisecond for as long as the
window lived (CPU use only; nothing was drawn wrongly).

win32u (`dlls/win32u/window.c`, `include/ntuser.h`): `NtUserCallHwnd_FlushWindowSurface`, a new `NtUserCallHwnd` code private to
win32u and dxgi (added last, like `NtUserCallHwnd_PresentClientSurfaces`, so that the existing values stay): flushes the
surface of the top-level window of the hwnd, now, and no other surface, and does not touch the idle timer.

dxgi (`dlls/dxgi/swapchain.c`, `factory.c`, `dxgi_private.h`): `dcomp_swapchain_repaint` reports the window a GDI repaint drew
into, and `dcomp_handle_repaint` flushes that window's surface with the new call while the mark is set; the message peek stays
for the repaints that did not draw through GDI. The settle repaint is unchanged.

Verification (wexbuild, Xvfb :95, fresh prefix, `WINEDEBUG=-all` and `+dxgi`; dcomp test of 3d083d95): `dcomp:dcomp` 20 runs per
width, repaints per run counted from the `+dxgi` trace, every run printed its three summary lines: before the change 31 to 254
(median 90 on x86_64, 33 on i386), 188 for one target at most; after 31 to 35 (median 33), 6 for one target at most, as with the
Wine ad162aaf sources (29 to 30, 6). 0 failures in all 80 runs (`test_dwm_alpha_toplevel`'s late repaint at 100 ms and the
settle repaint still end green). graphicscapture `capture` (composition off and on): 316 tests at x86_64, 318 (off) and 316 (on)
at i386, 0 failures. x11fx and user32 come from the batch.

Combined tree (BINT-15 0192e6690f8 plus this change, rebased 2026-12-12): `dcomp:dcomp` 5 runs per width, every run printed its
three summary lines, 0 failures, 3 todo, 0 flaky (the second-popup check of BINT-15 is plain there); repaints per run 37 to 42,
6 for one target at most, no 'requested again' (the try-wait of BINT-15 never timed out). graphicscapture `capture`, composition
off and on, both widths: 316 tests, 0 failures, a summary line each.

## server: stored file descriptors for read-back in session 0 (BWO-1 steps 1 and 2, Wine branch `claude/wo-stored-sd` 148e0319, 2026-12-12)

New `server/stored_sd.c`; hooks in `server/file.c` (`create_file`, `file_get_sd`, `file_set_sd`) and `server/change.c`
(`dir_get_sd`, `dir_set_sd`); `server/fd.c`'s `xattr_fget`/`xattr_fset`/`xattr_fremove` exported, plus a by-path
`xattr_get`. Session 0's server keeps a file's or directory's descriptor as set by a create with a descriptor, by
`SetSecurity`, or as inherited from a parent with a stored one, in `user.WINESD`, and returns it to queries. Design
after Samba's `vfs_acl_xattr` / `vfs_acl_common` (a versioned blob bound to the underlying permissions, falling back to
the descriptor made from them); no Samba code is used (Samba is GPL-3.0). The value is bound to the device, inode,
owner, group and permission bits and carries an HMAC-SHA256 under a machine key (`wexsd.key`, 0600, in session 0's
prefix, created at first use). Anything that does not verify, a file the server's user does not own, and every server
other than session 0's fall back to the descriptor made from the mode, as before.

Enforcement is unchanged (owner, 2026-12-12): `obj->sd` stays the descriptor made from the mode, and
`check_object_access` and the open path never read the attribute. A create without a descriptor costs one `getxattr`
on the parent in session 0, nothing for users. No result cache; per-user keys are step 3.

Test: `scripts/probe-stored-sd.c` in the lab VM, session 0 and as a user, 64- and 32-bit, against Windows 11 rows:
`docs/STORED_FILE_DESCRIPTORS.md` ("Results, steps 1 and 2"). Wine `advapi32:security`, `ntdll:file`, `kernel32:file`
at both widths: the same failures with the base server and the new one.

## advapi32: SetSecurityInfo inherits a file's DACL as Windows does (BWO-1, Wine branch `claude/wo-autoinherit` d1ef15ca, 2026-12-12)

`dlls/advapi32/security.c` (`SetSecurityInfo`, `combine_dacls`): setting a file's or directory's DACL without
`PROTECTED_DACL_SECURITY_INFORMATION` (or with `UNPROTECTED_DACL_SECURITY_INFORMATION`, which Windows 11 treats the
same) marks it `SE_DACL_AUTO_INHERITED` (0x400) and adds the parent's inheritable ACEs also when the object was
protected (Windows 11 unprotects it); with `PROTECTED_DACL_SECURITY_INFORMATION` only the given ACEs are kept, marked
protected and auto-inherited (0x9404, as measured on the host). The inherited ACEs follow the rules the stored descriptors use for a new file or directory (object-inherit
for a file; container-inherit for a directory, object-inherit-only kept inherit-only; no-propagate drops the
inheritance flags; CREATOR OWNER/GROUP become the owner/group, a directory keeping an inherit-only copy; generic rights
mapped), and the combined ACL has no unused space. Before, object-inherit-only and container-inherit-only ACEs were
dropped with a FIXME and CREATOR OWNER was kept as such.

Real-access change (accepted as Windows parity, Orchestrator 2026-12-12): the Unix mode follows the combined DACL as
before, so a DACL set without `PROTECTED_DACL_SECURITY_INFORMATION` on a directory that was protected now also gets
the mode bits its newly inherited ACEs grant (in session 0, `drwxrws---` became `drwxrwsr-x` under `C:\ProgramData`).
Windows grants those rights too. A program that wants a private directory passes
`PROTECTED_DACL_SECURITY_INFORMATION`, which keeps only its own ACEs and their mode (lab: `drwxrws---`).

Test: host rows `docs/probe-results/host-win11-setnamed-inherit-20261212.txt` and
`host-win11-setnamed-flags-20261212.txt` (`PROTECTED_`, `UNPROTECTED_`, no-propagate ACEs); session 0 with the
stored-descriptor server `wine-woai-s0-20261212.txt` and `wine-woai-flags-s0-20261212.txt` (equal to the host apart from the owner and the parent's own ACEs), the user's
prefix `wine-woai-user-20261212.txt` (read-back and modes unchanged); advapi32 `security` (a `todo_wine` row for
0x400, read back from the mode outside a stored descriptor): the same failures at both widths.

## win32u, wined3d, graphicscapture: GDI output to a window without a redirection bitmap is dropped (2026-12-12)

Wine branch `claude/bint14-noredirection-dc`, on the BINT-16 change 464b4e3c75b (one graphics change per batch; it touches the
same win32u surfaces). Fixes BINT-14.

Behaviour on Windows (Windows 11 26300 host probe, 64 and 32 bit, composition on; a popup with `WS_EX_NOREDIRECTIONBITMAP`, a
child of it, and a variant with the style on the child only): painting into the DCs of the top-level or of its child
(`GetDC`, `BeginPaint`) is dropped: `GetPixel` of the DC is `CLR_INVALID`, `BitBlt` from the DC copies black, the screen shows
nothing of it; a DXGI flip-model swap chain on the HWND shows, also over a later GDI fill; a child with the style under an
ordinary top-level is not affected, so the top-level's style decides.

win32u (`dlls/win32u/dce.c`, `update_visible_region`): a DC of a window whose top-level has the style, and that would get the
top-level's window surface, gets the dummy surface and an empty visible region instead. A window without a surface, which GL
paints directly, is left as it is: giving it an empty visible region broke OpenGL presentation (dcomp `test_dwm_alpha_gl`,
graphicscapture), so with composition off a GDI fill over a GL swap chain is still visible there. `NtUserGetDCEx`: the new flag
`DCX_WINE_COMPOSITION` is part of the DC cache match and always makes a cache DC (`DCX_CACHE` is added), so the composition never
gets a window's own or class DC (`CS_OWNDC`, `CS_CLASSDC`): that would give the application's long-held DC the surface.

The drop applies only with composition on (`dwm_composition_enabled` in dce.c, dwmapi's `DwmIsCompositionEnabled` rule: the
`Composition` and `DwmService` values of `Software\WineExplorer\Shell` when both exist, else Windows 8.1 or later), read once
per process like dwmapi does. With composition off nothing hides such a window, and Notepad's WinUI popups were never painted
(UWP agent, 5 of 5 runs). The value does not change in a running process, so an existing window's DCs behave the same
before and after a registry change; it applies to processes started later. Test: `user32:win` reads the same values and
expects the fill to stay visible with composition off (lab: both widths, composition default, on and `Composition=0`).

`DCX_WINE_COMPOSITION` (`include/wine/dcomp_underlay.h`, 0x08000000, not defined by Windows' headers or by `winuser.h`): the DC
keeps the window's surface. Passed by the composition's own users: wined3d's swap chain DC (`GetDCEx` at creation), the GDI
presentation and repaint of a swap chain and of a composition target, and its readbacks of the window's pixels; and
graphicscapture's `grab_window`, which reads a window's own picture. An application that passes the bit gets what it got
before. No mask in `NtUserGetDCEx`: the bit is harmless there.

Not covered: `BitBlt` from a dropped DC leaves the destination as it was (Windows writes black); `PrintWindow` of such a window
returns the sentinel too.

Tests: `user32:win` `test_no_redirection_bitmap_dc` (a plain window and a child with the style under it keep their painting; a
no-redirection top-level and its child give `CLR_INVALID`; the cache gives a plain window a normal DC after one without; a held own DC (`CS_OWNDC`) stays dropped across the
composition's `GetDCEx` with the flag, which is not the own DC); `dcomp`
`test_plain_toplevel`: a GDI fill into a composition popup does not show. In `user32:win` the main process has 2 failures with the change, `win.c:10785` and `:10786` (transparent window hit
testing), which are not this change's and are in every run; without the change the test adds 2 (the no-redirection top-level
and its child), and on the first version of the change, before the own-DC rule, its own-DC case added 2 (measured: 4 in all). The
dcomp check also passes without it, because BNPAD-31's repaint draws the kept composition over the application's flush, so it guards the
behaviour and does not separate before from after.

Verification (wexbuild, Xvfb :95, fresh prefix, x86_64 and i386, `WINEDEBUG=-all`): a small probe program (the one run on the
Windows host, lab-only, not in the repository), the host's numbers above against Wine with the change: top and child `GetPixel` `CLR_INVALID`, a swap chain stays
magenta over a GDI fill with composition on (the host: magenta). `user32:win` 2 failures (the two named above, as before),
`dcomp` composition off: 0 failures, composition on: one failure, `dcomp.c:3122` (`test_dwm_alpha_gl`, screen pixel 95ff25),
which is there without the change too (4 runs, 2 per width); graphicscapture `capture`, composition off and on: 316 to 317
tests, 0 failures. x11fx (`x11-effects-compare.sh`): 0 pixels differ from the reference. Notepad/WinAppSDK: see the Orchestrator's
batch notes.

## server, advapi32: generic rights in a file's new DACL mapped as Windows 11 stores them (BWO-5, Wine branch `claude/wo-store-generic` 5f74215a, 2026-12-13)

`server/stored_sd.c` (`stored_sd_for_create`): a descriptor supplied when session 0 creates a file or directory is
stored with generic rights mapped (file mapping) in every allowed or denied ACE that is not inherit-only; inherit-only
ACEs keep them, as on Windows. `dlls/advapi32/security.c` (`add_explicit_aces`, `explicit_dacl`, used by
`combine_dacls` and the `PROTECTED_DACL_SECURITY_INFORMATION` path of `SetSecurityInfo` for files): an ACE with generic
rights that is also inheritable is split into the mapped ACE without inheritance flags and, on a directory, an
inherit-only copy keeping the generic rights (and its no-propagate flag); other ACEs with generic rights are mapped in
place. Before, both kept generic rights as given, so `GENERIC_READ` read back as 0x80000000 where Windows gives
0x120089. Read-back only: enforcement stays by the Unix mode, and the mode follows the same rights either way.

Test: host rows `docs/probe-results/host-win11-store-{leaf,gen,gen2,inh,inh2}-20261213.txt`; session 0 rows
`wine-store-round{12,13,14}-s0-20261213.txt` (equal to the host's but for the intermediate parents, which read back
from the mode by design); advapi32 `security` (root prefix): the same 4 failures at both widths.

## server: protected-process rights as measured (BWO-7, Wine branch `claude/wo-d-creatormask` ee19a649, 2026-12-13)

`server/protection.c` (`allowed_access`, `protection_creator_access`), comments in `process.c` and `thread.c`.
Another process opens a protected process with SUSPEND_RESUME, QUERY_LIMITED, SET_LIMITED and SYNCHRONIZE only, at
every signer but WinSystem (QUERY_LIMITED and SYNCHRONIZE, unchanged): TERMINATE and SET_QUOTA are dropped for the
Windows, App and Authenticode signers, matching the Windows 10+ measured set (elevated Windows 11 host, with and
without SeDebugPrivilege). The creator's handles to a protected child it does not dominate are clamped to Windows 8's
creation mask, `0x101801` on the process and `0x100c02` on the first thread, for every requested access (Wine's
`CreateProcess` asks for `*_ALL_ACCESS` where Windows asks for MAXIMUM_ALLOWED); light Antimalware and Lsa keep
THREAD_RESUME on the thread (`0x101c00`). Thread opens by other processes are unchanged. Only a server built with
`-DWEX_B238_PP_LAB_TEST` creates a protected process, so shipped behaviour does not change.

Test: `scripts/b238-pp-probe.c` `create 0`..`8` and `ntcreate 0x52`, session 0, 64- and 32-bit, lab servers before and
after (`docs/b238/wod-rights-r15-s0-20261213.txt`, `wod-rights-r16-s0-20261213.txt`; `docs/PROTECTED_PROCESSES_WO2.md`).

## twinapi.appcore: AppVisibility (Snipping Tool's snip, Wine branch `claude/app-visibility` 8a813570, 2026-12-13)

On `development` ba63d09f, one commit; merges cleanly onto 825c7274. `CLSID_AppVisibility`
({7E5FE3D9-985F-4908-91F9-EE19F9FD1514}, registered in `activation_manager.rgs`) with `IAppVisibility` and
`IAppVisibilityEvents` (added to `include/shobjidl.idl` as `local`: both take an HMONITOR, which Wine cannot marshal,
so actxprxy generates no proxy for them). Snipping Tool creates it after its capture frame and fails fast without it.
Like Windows 10 and later, every valid monitor reports MAV_NO_APP_VISIBLE and the launcher is never visible; sinks are
kept and never called. Invalid monitors, Advise without a sink and Unadvise of an unknown cookie fail with
E_INVALIDARG (as on Windows 11). The object is thread-safe and aggregates the free-threaded marshaler, so an apartment
it is handed to calls it directly (there is no proxy to fall back on). Tests: new `twinapi.appcore/tests/visibility.c`
(27 checks, including a hand-over from an STA to an MTA thread, which fails without the marshaler); the whole module
passes at both widths with 0 failures.

Checked in the lab (U1 candidate with Wine development d23375ac and WineExplorer df50a318 modules, XamlShim 0.3.12):
wineboot registers the class in both registry views, and Snipping Tool 11.2609's New, a dragged 400x280 snip and its
editor work end to end; the clipboard holds the snip as PNG and CF_DIB (400x280).

## services: launch-protected services (BWO-10, Wine branch `claude/bwo10-launch-protected` 618b4139, 2026-12-13)

`include/winsvc.h`, `include/wine/svcctl.idl`: `SERVICE_CONFIG_LAUNCH_PROTECTED` (12),
`SERVICE_LAUNCH_PROTECTED_INFO` and the `SERVICE_LAUNCH_PROTECTED_*` values, as the public headers document them.
`dlls/sechost/service.c`: the level passes through `ChangeServiceConfig2A/W` and `QueryServiceConfig2A/W`.
`programs/services`: the setting is stored as the service's `LaunchProtected` value. It is set by SYSTEM or an
enabled administrator only (`ERROR_ACCESS_DENIED` otherwise, even when the service's descriptor grants
`SERVICE_CHANGE_CONFIG`); values above 3 give `ERROR_INVALID_PARAMETER`. Session 0's service manager starts such a
service through `PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL` and `CREATE_PROTECTED_PROCESS` (1 Windows, 2 Windows light,
3 Antimalware light), with the account token as before. Any other service manager (a plain prefix) fails the start
with `ERROR_INVALID_IMAGE_HASH`, which is also what a shipped server answers for every protection level, so nothing
shipped starts protected. The creator's handle to a protected process has no SET_QUOTA (BWO-7), so the process does not
join the job that reports service exits; a threadpool wait on its handle posts the same exit message.

Test: `dlls/advapi32/tests/service.c` (`test_queryconfig2`: default 0, an invalid value, set and read back; the
protected value on Windows not measured, marked `broken`), 0 failures at 64 and 32 bits; `programs/services/tests`
0 failures (64-bit). Lab: `scripts/bwo10-service-probe.c`, round 17 (`docs/b238/bwo10-service-r17-20261213.txt`):
a NetworkService service with an unrestricted service SID starts at 0x51, 0x52 and 0x31, both widths; its token
is S-1-5-20 with its S-1-5-80 SID; another process opens it with QUERY_LIMITED and SYNCHRONIZE only; an abrupt exit
is reported as 1067; a standard user's change is refused; the shipped server refuses the start (577).

A change of the value while the service runs applies at its next start. The protected process cannot join the job that
reports exits (its creator has no SET_QUOTA on it), so a thread-pool wait on a SYNCHRONIZE handle posts the same exit
message; if that wait cannot be set up, the start fails with its error and the process is ended (the creator keeps
TERMINATE). A standard user's change is refused with ERROR_ACCESS_DENIED (lab round 20,
`docs/b238/bwo10-service-r20-20261213.txt`).

Correction (2026-12-13, BWO-9's branch below): the open masks are now per signer; the Windows signer gets
0x103901 / 0x100c02, which this section's single set was too strict for.

## server: protected-process masks by signer, token opens masked (BWO-9 and a BWO-7 correction, Wine branch `claude/bwo9-signer-masks` fb35fe2e, 2026-12-13)

`server/protection.c` (`allowed_access`, `protection_token_mask`, `protection_creator_access`), `server/process.h`,
`server/token.c` (`open_token_handle`, used by both branches of `open_token`). Provisional: the masks follow the Windows 11 host measurements per signer; the mechanism is not confirmed (provisional); unmeasured signers are not modelled.

- Opens of a protected process and its threads by a caller that does not dominate it, by the target's signer:
  Windows (PP and PPL) 0x103901 / 0x100c02 (TERMINATE and SET_QUOTA back, THREAD_RESUME gone: BWO-7 shipped
  0x103800 / 0x101c02 for it); WinTcb and Antimalware 0x103800 / 0x100c00; WinSystem 0x101000 / 0x100800 as before.
  App, Authenticode, Lsa and CodeGen keep the earlier sets.
- Token opens of such a process (or of one of its threads): TOKEN_QUERY for Windows and Antimalware; TOKEN_QUERY,
  QUERY_SOURCE, DUPLICATE, IMPERSONATE and READ_CONTROL for WinTcb; READ_CONTROL for WinSystem and every unmeasured
  signer. A right outside the mask is refused; MAXIMUM_ALLOWED resolves inside it; the token's descriptor decides
  within it, as before. A dominating caller is not masked.
- The creator clamp (0x101801 / 0x100c02) is unchanged; a creator keeps THREAD_RESUME on its thread handle at the
  levels whose thread set lacks THREAD_SUSPEND_RESUME (0x101c00), now independent of the open-path set.
- Windows 8 masks its protected processes with one set, 0x101801 on the process and 0x100c02 on the thread (token: query only); that is not modelled: the Windows 10+ per-signer values are the default.

Only a server built with `-DWEX_B238_PP_LAB_TEST` creates a protected process, so shipped behaviour does not change.

Test: `scripts/b238-pp-probe.c` `create 1`, `2`, `3`, `0`, `4`, `8` and `ntcreate 0x72` (process, thread, token and
creator rows), session 0, 64- and 32-bit, lab servers before (BWO-7) and after (`docs/b238/bwo9-signer-r26-s0-20261213.txt`;
the lab creates no WinTcb or WinSystem process, 577). Module tests with the change (normal server, both
widths): kernel32:process, ntdll:info and ntdll:om pass; advapi32:security has its 4 known failures (B274), as
without it.

## server: a session 0 program impersonating a client of a user's session opens that client's process (BWO-11, Wine
branch `claude/bwo11-bridge-client-pid` 1c3557f3, 2026-12-13)

`server/session0.c` (`link_token_session_ok`, `link_bound_token_own`), `server/session0.h`, `server/session0_x.c`
(the X OPEN of a process and the X4 token call); the ClientPID comment in `dlls/rpcrt4/rpc_binding.c`. Session 0
describes its thread's effective token when it opens a process of a user's server (M3); a program impersonating a
pipe client of that session describes the client's token, of that session, and the user's server took only
tokens of session 0, so the open failed with access denied before the process descriptor was checked. A user's
server now also takes a token of its own session for those two requests only; a launch (X launch) and every other
request keep session 0's tokens only. Session 0 binds what a user's server describes to that server's own user
and session, so a token of the owner's session came from that session: no relay between user servers (condition
4). The process descriptor and the mandatory label decide as for a local open.

Test: `scripts/bwo11-pipe-probe.c` (a session 0 server on an `lrpc\` pipe, a wineuser client: plain, Low
integrity, or restricted to ALL APPLICATION PACKAGES and Everyone), lab rounds 22-24, shipped server before and the
fix after, both widths (`docs/b238/bwo11-client-r22-24-20261213.txt`): the impersonated opens equal the client's
own local opens with the same token (MAXIMUM_ALLOWED less WRITE_DAC and WRITE_OWNER, which a remote process object
never grants); a launch into the session while impersonating stays refused, as SYSTEM it runs; SYSTEM's opens are
unchanged. The lab tree predates WO-A, so the rpcrt4 comment was not built there.

## server, ntdll: session 0 duplicates a disk file handle out of a user session's process (BWO-12, Wine branch
`claude/bwo12-dup-handle` 88893cb4 on BWO-11's 1c3557f3, 2026-12-13)

`include/wine/wex_session0.h` (`WEX_X_DUP`, `WEX_PCALL_DUP`, the request and reply), `server/session0_x.h` (a `dup`
kind op), `server/session0_x.c` (the `WEX_X_DUP` frame), `server/session0_xproc.c` (`xproc_dup` in the owner,
`pcall_dup_done` in session 0), `server/session0.c` (the session link's descriptor), `dlls/ntdll/unix/server.c`
(`NtDuplicateObject`), `dlls/ntdll/unix/process.c` and `unix_private.h` (`remote_process_dup`).
`DuplicateHandle` in session 0 with a user session's process as the source (a reference M3 opened, which needs
PROCESS_DUP_HANDLE) and the caller as the destination failed with `STATUS_NOT_SUPPORTED`. ntdll falls back to a
duplicate call through the process reference: the process's server looks the handle up by value and, for a disk
file only, re-opens its descriptor with the access the source handle has intersected with the request (Windows'
rule for `DuplicateHandle`; `DUPLICATE_SAME_ACCESS` takes the source's) and sends it. Session 0 checks the
descriptor again (a regular file, opened for no more than the rights) and makes a file object over it. Every other
type stays `STATUS_NOT_SUPPORTED`, with a FIXME once per type (events come next, as their own change);
`DUPLICATE_CLOSE_SOURCE`, pseudo-handles and destinations other than the caller are not served. Session 0's session
link used to close every descriptor (C4); it now passes an X frame's descriptor to `x_conn_frame`, which keeps it
only on the reply to a call of session 0 that asked for one. The access asked for on the duplicate is not measured
on Windows; the intersection is Windows' documented behaviour.

Test: `scripts/bwo11-pipe-probe.c` (the client also hands over a read-write temporary file; the server duplicates
with the same access, asking for read and write, and for read, and reads and writes a byte through each), lab round
27, BWO-11 before and BWO-12 after, server/client 64/64, 32/32 and 64/32, impersonating and as itself
(`docs/b238/bwo12-dup-r27-20261213.txt`): before, every duplicate 50; after, a read-only source gives 0x120089
whatever is asked and the write fails with 5; a read-write source gives 0x13019f (same access) or 0x12019f (read and
write asked, DELETE not) and writes, or 0x120089 (read asked) and the write fails with 5; the event stays 50. Module
tests with BWO-11 and BWO-12 built in, 64 and 32 bits: kernel32:process, kernel32:pipe and ntdll:om 0 failures;
ntdll:file 8 failures, the same 8 in the unpatched tree (run as root: read-only and access-denied cases).

## server: session 0 duplicates an event out of a user session's process (BWO-12 event case, Wine branch
`claude/bwo12-event` 19031787 on the file case's 88893cb4, 2026-12-13)

`include/wine/wex_session0.h` (`WEX_X_DUP_EVENT`), `server/session0_x.h` (the `dup` op returns an object),
`server/session0_x.c` (`x_ref_add`; `WEX_X_DUP` names the new reference; `x_peer_owns_id` in a session's server),
`server/session0_xproc.c` (`xproc_dup`'s event branch, `pcall_dup_done`'s), `server/session0_xsync.c`
(`x_rsync_from_dup`, a stand-in without a name; a wait on two owners refused), `server/thread.c` (session 0 routes
waits on stand-ins and ends a thread's remote waits). The event stays in its session's server, where its state is:
the owner makes a reference for session 0 with the source handle's access intersected with the request, and
session 0 holds X1's stand-in over it, so Set, Reset, Pulse and queries are `WEX_X_SYNC` calls and waits `WEX_X_WAIT`
calls served by the owner, as session 0 serves X1's in the other direction. A session's server takes any thread id
outside its own blocks from session 0 (it does not know session 0's blocks). Not duplicated: a stand-in for one of
session 0's own Global objects (opened by name), directories (File type on Windows: a known gap), other types. The
file case's re-open got a comment: the owner server's credentials open the inode again, the Windows rights limit it,
and a file unlinked since works, as intended.

Test: `scripts/bwo11-pipe-probe.c` (the client sets, resets and reports its event on the server's commands), lab
round 28, the file case before and this after, server/client 64/64, 32/32 and 64/32, impersonating and as itself
(`docs/b238/bwo12-event-r28-20261213.txt`): before 50; after, the duplicate has the source's access, sees the client's
set (a wait already blocked ends on it), and its reset, set and pulse are what the client sees; a SYNCHRONIZE-only
duplicate cannot set (5); file rows unchanged. Module tests with BWO-11 and BWO-12 built in, 64 and 32 bits:
kernel32:process, ntdll:om and ntdll:sync 0 failures; kernel32:sync 1 (sync.c:340, a todo that succeeds as root),
the same in the unpatched tree.

## server: jobs given at creation to a protected process (BWO-8, Wine branch `claude/bwo8-job-creation` d66fe7bb, 2026-12-13)

`server/process.c` (`new_process`). A creation-time job list and an inherited job that would keep the process are
joined whatever the creator may hold on a protected child; before, both were judged as an open by the creator for
`PROCESS_SET_QUOTA | PROCESS_TERMINATE` and, with BWO-7's creation clamp, always failed with 5. One refusal is
kept, inferred: a protected creator that does not dominate the new protected process may not place it in a job (5).
A later `AssignProcessToJobObject` through the creator's clamped handle is unchanged (5). Only a server built with
`-DWEX_B238_PP_LAB_TEST` creates a protected process, so shipped behaviour does not change.

Test: `scripts/b238-pp-probe.c` `jl`, `d2` and `as` (a protected creator), session 0, 64- and 32-bit, lab servers
before and after (`docs/b238/bwo8-jobs-r25-s0-20261213.txt`).

## windows.graphics: BitmapDecoder, BitmapEncoder and BitmapTransform on WIC (BNPAD-32 step 2, Wine branch `claude/bitmap-codec` a945067a, 2026-12-14)

`include/windows.graphics.imaging.idl` gains the codec interfaces, enums and runtime classes from the published contract
(written by hand). `dlls/windows.graphics/codec.c` (new) puts them on WIC: the decoder reads what WIC reads (CreateAsync,
CreateWithIdAsync over shcore's `CreateStreamOverRandomAccessStream`), and gives frames, packed pixel data and
SoftwareBitmaps in any SoftwareBitmap format. The encoder writes one frame from `SetPixelData` or `SetSoftwareBitmap`, in
the format its codec takes (Bgra8 JPEG becomes 24bppBGR). `BitmapTransform` scales (WIC scaler), then flips and rotates,
then crops to Bounds. Codec ids are the WIC CLSIDs, PNG decoding being `CLSID_WICPngDecoder2` as on Windows; failures
arrive through the operation with Windows' codes. Properties, thumbnails, previews, multi-frame encoding, transcoding,
EXIF orientation, colour management and the codec enumerators are FIXME stubs. `async.c` and `async_private.idl` are
stock copies from windows.devices.enumeration; `imaging.c` shares its WIC helpers; `private.h` gains
`DEFINE_IINSPECTABLE_OUTER`. The module imports shcore.

Test: `windows.graphics` `codec` (398 checks) passes on the Windows 11 host and in the lab at both widths; `imaging`
unchanged (684, 0 failures). Snipping Tool's snip does not use these classes (it calls WIC directly).

## d3d11 private slot 4 and msctf's handwriting routing callback: Notepad's teardown (BNPAD-41, Wine branch `claude/bnpad41-teardown` 6a62b6c4, 2026-12-14)

- `dlls/d3d11/device.c` (c39f4627): slot 4 of the private compositor interface `{26c5dc23-...}` is a no-op returning
  S_OK, like slot 3, instead of the stub exception. Slot 3 registers an object of the caller and slot 4 unregisters it
  (traced in Notepad 11.2609 on Windows 11: dcomp and the Windows App SDK framework register at start and unregister the
  same objects at close). On Windows neither slot calls the object or writes through its arguments, both return 0, and
  slot 4 takes an object that is not registered and NULL (`tests/uwp/alpc/d3d11-slot34-probe.c`).
- `dlls/msctf/msctf.c`, `msctf.spec` (6a62b6c4): `RegisterHandwritingInputRoutingCallback` (64-bit) takes four
  arguments and holds one callback: a call adds a reference to the new callback and releases the one it replaces, a NULL
  callback releases it, nothing is written through the other arguments, S_OK. It wrote a cookie through the second
  argument before, which in Notepad holds an object pointer, and Notepad's close call `(NULL, 4, ...)` faulted on address
  4 (`tests/uwp/alpc/msctf-hwroute-probe.c`).

Test: both probes give the same output on the Windows 11 host and under Wine (wexgpo3, Wayland). Notepad 11.2609 in the
lab (Wayland under wexcomp) now runs its teardown after WM_CLOSE without the fail-fast and without the page fault.

## server: an explicit access in session 0's duplicate is checked against the object (BWO-13, Wine branch
`claude/bwo13-dup-access` f783134f on BWO-12's 19031787, 2026-12-14)

`include/wine/wex_session0.h` (`struct wex_x_dup_req` gains `caller_size`; the request carries descriptions),
`server/session0_x.h` (the `dup` op takes the caller's and the destination's tokens), `server/session0_x.c`
(`WEX_X_DUP` frames count their descriptions; the dispatcher turns them into tokens through `link_bound_token_own`),
`server/session0_xproc.c` (`xproc_dup`'s access rule; `x_process_call` describes session 0's caller and, when its
thread impersonates, its process; `pcall_dup_done` takes a MAXIMUM_ALLOWED grant). BWO-12 gave a duplicate the
source handle's access intersected with the request. Windows checks the request against the object instead (measured
on Windows 11 for an event: a QUERY-only client handle duplicated with QUERY_STATE | MODIFY_STATE gives both), as
Wine's own `duplicate_handle` does within one server: the request decides, and a request for more than the source
holds must pass the object's descriptor for the caller and for the destination. The owner's server does that check
with session 0's described tokens; DUPLICATE_SAME_ACCESS still gives the source's access. Files follow the event case
(inferred: unmeasured on Windows); their re-open under the owner's credentials still bounds what the descriptor can do.

Test: `scripts/bwo11-pipe-probe.c` (a QUERY-only client event, and one with a DACL giving Everyone 0x100001 only),
lab round 29, BWO-12 before and this after, server/client 64/64, 32/32 and 64/32, impersonating and as itself
(`docs/b238/bwo13-dup-access-r29-20261214.txt`): before, the QUERY-only event asked for 0x3 gives 0x1; after, 0x3 and
session 0's set reaches the client; the DACL event refuses 0x3 (5) and grants 0x1 and 0x100001; round 28's rows
unchanged except that read-write asked of a read-only file is now refused (5) instead of narrowed. Module tests with
BWO-11 to BWO-13 built in, 64 and 32 bits: kernel32:process, ntdll:om and ntdll:sync 0 failures; kernel32:sync 1
(sync.c:340, a todo that succeeds as root), the same in the unpatched tree.

## dwmapi, win32u: a DwmAlpha window's system backdrop is a flat opaque fill when no material draws it (BINT-19, 2026-12-14)

`dlls/dwmapi/dwmapi_main.c` (`update_backdrop`), `dlls/win32u/dce.c` (`apply_dwm_backdrop`),
`include/wine/dcomp_underlay.h` (Wine `claude/bint19-flat-backdrop` 36639e1b7dc, two commits on development 846850ff).

The flat backdrop of the extended frame (`__wine_dwm_backdrop`, F3F3F3 light and 202020 dark, the colour Windows shows
for Mica with transparency effects off) was published only for windows without DwmAlpha, on the assumption that a
DwmAlpha window gets its material from the compositor. With DwmMaterials off (the default) the shell's bridge asks the
compositor for no backdrop, so a DwmAlpha window that asked for a system backdrop and extended its frame (Windows
Notepad: attribute 38, DwmExtendFrameIntoClientArea top 75) kept a transparent caption and tab strip over the desktop.
Now dwmapi publishes the colour for DwmAlpha windows too while materials are off, with the flag 0x02000000 (a COLORREF
has no bits above 23, so the flags cannot collide with a colour), and the window surface flush fills the transparent
pixels of the margins with it at full alpha (without the flag it keeps the pixel's alpha, as before). With materials on
nothing changes: the compositor draws the material, no colour is published.

Test: `scripts/check-wayland-island-backdrop.sh` (`scripts/island-backdrop-probe.cpp`, Notepad's DWM calls) under headless
wexcomp on the WineExplorer-B136 VM, DwmAlpha=1, both widths: DwmMaterials off, before the change the strip is 000000
(transparent over the compositor's black), after it F3F3F3 light and 202020 dark (ISLAND_BACKDROP_PASSED). DwmMaterials
on: the strip reads 000000 before and after (this compositor has no material path; the sample is the same, nothing was
published). Not run: Notepad itself, the Xvfb `island-backdrop.sh` (no DwmAlpha there, the code path is not reached), the
dwmapi/win32u Wine tests.

## winewayland.drv: the client of a DwmAlpha window is opaque also with a shape (BINT-21, 2026-12-14)

`dlls/winewayland.drv/window_surface.c`. The surface of a DwmAlpha window is ARGB and GDI leaves the alpha of the client
pixels at 0, while the compositor blends premultiplied (out = src + dst x (1 - a)), so what lies behind the window was
added to its client: white over a bright desktop, F9 over black, the desktop's icon labels ghosting through. The driver
already forced alpha 0xff outside the glass margins (`wayland_window_get_dwm_opaque_region`) but only when the surface
had no shape, and most flushes of such a window carry one. The alpha is now forced with or without a shape (the shape
zeroes the pixels outside it afterwards); only the opaque claim to the compositor stays off for a shaped surface.
Windows with a sheet of glass (all margins -1) and layered windows keep their own alpha (that code path is unchanged).

Test (`scripts/island-backdrop-probe.cpp` with `ISLAND_POS`, `ISLAND_BRUSH`, `ISLAND_SHEET`, `ISLAND_LAYERED`; desktop
colour set in the prefix; B136 VM, shell session, x86_64 and i686): client reads the same over desktops (0,0,0),
(20,20,20) and the default blue, and over the desktop icon labels; a sheet-of-glass window still reads 255 over
(20,20,20) (additive, alpha kept) and 249 over black; a layered window is opaque over both; the BINT-19 caption strip
still reads F3F3F3/202020 with DwmMaterials off (both widths) and 000000 with materials on, as before.

Not run: Notepad itself, winewayland/user32 Wine tests.

## winewayland.drv: with the shell compositor an owned popup stays a toplevel (BINT-18, 2026-12-14)

`dlls/winewayland.drv/window.c` (`is_window_managed`; Wine `claude/bint18-popup-managed`, one commit on development
846850ff).

A WS_POPUP window shown or hidden with SWP_NOACTIVATE is "not managed" in the driver, and an owned unmanaged window
became a subsurface of its owner. Its stacking was then shared with the owner's other subsurfaces (WinUI islands and
client surfaces), which are all placed directly above the owner (`place_above(owner)`) on every update, so a popup
placed after an island lands below it: Windows Notepad's menu (PopupHost, shown activating, hidden, shown again with
SW_SHOWNA) was drawn under its status bar. With the wex manager present (the shell's compositor) an owned WS_POPUP is
now managed (managed here means: not a subsurface; no decoration or activation change) and stays an xdg_toplevel
that the compositor places above its owner. Without the wex manager nothing changes (stock Wine's subsurface path).

Test: `scripts/island-backdrop-probe.cpp` (ISLAND_POPUP=1, ISLAND_SHOWNA=1, ISLAND_STOCK=2) in the shell session on the
WineExplorer-B136 VM, wexcomp, both widths: before, a stock owned popup raised again with SetWindowPos(HWND_TOP) was
drawn under the status-bar island; after, it is above (and, as before, not clipped to its owner). The Notepad-like
popup (class PopupWindowSiteBridge, 0x94000000, exstyle 0x08200000) hidden and shown with SW_SHOWNA is a toplevel, fully
above the islands. A combo drop list still draws. Without the shell (plain wexcomp) the popups are unchanged.
Focus (ISLAND_FOCUS=1 and 2, a stock popup shown with SW_SHOWNA, a WS_EX_NOACTIVATE tooltip, a combo list closed or open,
3 keys typed with wtype after the popups appear, both widths): the owner stays foreground and active, the edit control
keeps the focus and all 3 key presses reach it, as without any popup. Under the shell WM_WAYLAND_SET_FOREGROUND is
already ignored (`window.c`, the shell focuses only on Wine's own activation requests), so a managed popup cannot take
foreground through wl_keyboard.enter.
Not run: Notepad itself, the winewayland and user32 Wine tests, other owned popups under the shell (menus, tooltips:
tooltips and menus are topmost and were managed already).

## Notepad's "Custom rewrite" (BNPAD-43, Wine branch `claude/bnpad43-winrt-proxy` 235034c7, 2026-12-14)

Four commits on `development` 2199ca9c (the fourth, 235034c7, adds tests). Notepad 11.2609 fail-fasted when "Custom
rewrite" was chosen.

- `dlls/ntdll/rtl.c`, `ntdll.spec`, `dlls/ntoskrnl.exe/ntoskrnl.exe.spec`, `include/winnt.h`, `include/winternl.h`
  (f5544f64): `RtlInitializeCorrelationVector`, `RtlIncrementCorrelationVector`, `RtlExtendCorrelationVector` and
  `RtlValidateCorrelationVector` with `CORRELATION_VECTOR`, exported from ntdll and ntoskrnl (Notepad looks the
  initializer up in ntoskrnl.exe and throws `std::runtime_error` without it). Behaviour from the host's ntdll as a black
  box (`tests/uwp/alpc/cv-probe.c`): base64 of the GUID's first 12 or 16 bytes, extensions of at most 10 digits up to
  INT_MAX (an increment past it is written as INT_MIN), Increment and Extend stay below 64/128 characters, Validate
  allows them, Increment validates first and Extend does not. Test: ntdll `rtl` `test_correlation_vector`.
- `tools/widl/proxy.c`, `widl.c`, `register.c`, `parser.y`, `dlls/wintypes` (57455f0b): widl names interfaces by their C
  name in proxies, stubs and IID files (unchanged for COM interfaces; the full tree's 72 proxies regenerate and build),
  allows a `PSFactoryBuffer` coclass in a Windows Runtime file and then registers its interfaces and factory. New
  `wintypes_proxy.idl` registers marshalers for `VectorChangedEventHandler<Object>`, `IObservableVector<Object>`,
  `IVectorChangedEventArgs` and `IInspectable`, as Windows does with its own: C++/WinRT puts a non-agile handler in an
  agile reference, which marshals it at once (`tests/uwp/alpc/agref-probe.cpp`: on the host the handler marshals and
  is called from the MTA through the STA). The `IVector` family stays out until the IDL carries `GetMany`'s array sizes.
- `dlls/twinapi.appcore/http_filter.c` (new), `classes.idl`, `main.c`, `private.h`, `Makefile.in`,
  `include/windows.web.http.idl` (72a01903): `Windows.Web.Http.Filters.HttpBaseProtocolFilter` with
  `IHttpBaseProtocolFilter` 1-5, `IHttpFilter`, `IClosable` and an `HttpCacheControl`; settings are kept with Windows'
  defaults (`tests/uwp/alpc/filter-probe.cpp` reads them on the host), requests, the cookie manager and the ignorable
  certificate errors are E_NOTIMPL like HttpClient's requests. IIDs and layouts from the MIT-licensed windows-rs
  bindings, checked against the host's GetIids.

Tests, each tree in its own prefix at both widths (clean 2199ca9c and the branch, both with WE 57b36d1e):
- widl: every generated proxy, IID, client, server, dlldata, typelib, resource and header file of the two trees
  compared (1241): the only differences are `include/windows.web.http.h` and twinapi.appcore's `classes_r.res` (both
  from the changed IDL); ole32, oleaut32, rpcrt4/tests and windowscodecs byte-identical; the tree had no Windows Runtime
  proxy before; the wintypes proxy files are new.
- ntdll `rtl`: `test_correlation_vector` passes. rtl.c:2419-2420 (`LdrLockLoaderLock` in non-blocking mode gets the
  lock) fails in the clean tree too (5 of 5 runs at 32 bits, 4 of 5 at 64), so it is a timing baseline, not this change.
- wintypes (with the new `marshal`, 12 checks; it fails 3 checks in the clean tree), twinapi.appcore (with
  `test_HttpBaseProtocolFilter` in `capabilities`, one todo_wine for the cookie manager), rpcrt4 `ndr_marshall`,
  `cstub`, `generated` and `server`, combase `roapi` and `string`: 0 failures at both widths on both trees.

Notepad 11.2609 in the lab (Wayland under wexcomp, batch 1224 plus these commits), fresh prefix each run: the drive
chooses "Custom rewrite" in 8 of 10 runs, and Notepad stays up, saves through Save as and closes in all 8 (ff 0, pf 0);
4 of 4 plain runs (type, save, close) pass. The other 2 runs hung at start, before the menu, in a Wine deadlock of two
threads in SetWindowPos (BNPAD-44), with no code of this change on either stack. Before, 5 of 5 menu runs ended in the
fail-fast.

## winewayland.drv: subsurfaces follow the Win32 z-order (BINT-20, 2026-12-14)

`dlls/winewayland.drv/wayland_surface.c`, `waylanddrv.h`. Every client surface (WinUI island) and every owned popup
that is a subsurface was placed directly above its owner with `wl_subsurface.place_above(owner)` on every
reconfigure, so their order was that of the last update, not the Win32 z-order. The owner now builds the order it
wants (bottom first: its own client surface, then its children's client surfaces in Win32 paint order, a window
before its own children, then owned popups that are subsurfaces), compares it with the order it last sent
(`sub_stack`), and only when the order or the set differs places each subsurface above the previous one. The
requests are flushed after the owner's commit.

Test (`scripts/island-backdrop-probe.cpp`, `ISLAND_ZORDER=1`): three identical-rectangle islands (red, green, blue),
`SetWindowPos` z-order changes at 2/5/8/11 s, the island centre sampled by grim after each step and compared with
the Win32 order the probe logs. Headless wexcomp in the B136 VM, shell session and plain compositor, x86_64 and
i686: PASS in all four. The previous code fails at step 2 (red shown where green is on top). With BINT-18
combined, the Notepad-like popup case is unchanged (magenta bbox (390,298)-(751,689) at both widths).

Not run: Notepad itself, winewayland/user32 Wine tests, a flag-on dcomp gate.

## App services, phase 4: background activation (2026-12-14)

`docs/uwp/APP_SERVICES.md` §4. Wine branch `claude/appsvc-bg-activation`, WineExplorer `claude/uwp-appservice-p4`.

Changes (Wine):
- `include/windows.applicationmodel.appservice.idl`: `IAppServiceTriggerDetails`, `IAppServiceTriggerDetails2`,
  runtimeclass `AppServiceTriggerDetails` (IIDs from the SDK metadata).
- `include/wine/appservice_broker.h`: HOSTED's flag `APPSERVICE_HOSTED_BACKGROUND` (the broker started the process
  for an open) and the start marker's name `WINE_APPSERVICE_BACKGROUND`. No new message kind.
- `include/wine/appservice_host.h`: `WexAppServiceHostEx` (a closed callback, `WEX_APPSERVICE_HOST_IF_DECLARED`,
  `WEX_APPSERVICE_HOST_ASYNC`, the HOSTED flags) and twinapi.appcore's `WexActivateForAppService`.
- `dlls/windows.applicationmodel/appservice_link.c`, `appservice_private.h`, `.spec`: `WexAppServiceHostEx`
  (`-private`): the HOSTED flags; a closed hook per hosted connection (the task is canceled, no `ServiceClosed`, as
  measured); the own catalog record decides IF_DECLARED (the lowest in-process app id, ignoring case); an
  asynchronous registration that the process's own opens wait for.
- `dlls/twinapi.appcore/appservice_task.c` (new): `BackgroundActivatedEventArgs`, the task instance
  (`IBackgroundTaskInstance`: InstanceId, TriggerDetails, Canceled, GetDeferral, Progress; `Task` is NULL with a
  FIXME), `AppServiceTriggerDetails`, the task deferral; the start marker read and removed at load.
- `dlls/twinapi.appcore/lifecycle.c`: a background process's Suspending and Resuming on the view's thread; Resuming
  waits for the Suspending handlers and their deferrals (or the 5 s deadline); `BackgroundActivated` raised.
- `dlls/twinapi.appcore/core_application.c`: a process the broker started stops after Initialize (no SetWindow,
  Load, Run, no window) and dispatches; `add_BackgroundActivated` makes a user-launched host serve its services.
- `dlls/twinapi.appcore/activation_manager.c`, `.spec`: `WexActivateForAppService` (`-private`): the activation
  manager's own path with the marker in the environment; the marker is always removed from the caller's environment.
- `dlls/twinapi.appcore/main.c` (DllMain), `private.h`, `Makefile.in`.

Changes (WineExplorer):
- `src/programs/appservicebroker/background.c` (new): the start of the host application for an open with no hosting
  process (one start per target, outside the lock), HOSTED's flag for the processes it started, the idle stand-in
  (15 s grace, then out of the providers and ended under one lock; an open meanwhile waits for the exit and a fresh
  start), a visible window keeps the process, a start that fails or a process that ends without HOST fails the
  waiting opens at once. `relay.c`, `broker.h`: the hooks; `Makefile.in`: `user32`.
- Tests: `tests/uwp/appservice/run-wine.sh` (new): the Windows-built fixture on Wine; `broker/brokertest.c`: the
  open after the host quit now starts the host and fails at once.

Test: wexgpo3, WoW64 build, the fixture built with MSVC (x64 and x86): single-declarer package 69 of 69 stable lines
as on Windows, default package 79 of 79 (phase 5's full-trust lines aside); the processes started for opens run
CreateView, Initialize, Suspending, Resuming before each BackgroundActivated (another thread), never SetWindow, Load,
Run or a window; every task gets Canceled (reason 7); none is left 15-16 s after the last close. Phase 3's tests
still pass at both widths: brokertest (ALL PASS; a started host that ends without HOST fails the open in 0.2-0.6 s)
and clienttest (ALL PASS). KNOWN_BUGS BAPPS-4:
with no session starter, a broker a packaged program started cannot start providers.

## App services, phase 5: FullTrustProcessLauncher (2026-12-14)

`docs/uwp/APP_SERVICES.md` §5. Wine branch `claude/appsvc-fulltrust` (four commits), WineExplorer `claude/uwp-appservice-p5`.

- d8380b49, `include/winternl.h`: Wine-private `TokenWinePackageFullTrust` (1001); `dlls/ntdll/unix/security.c`,
  `dlls/wow64/security.c`: it splits AUMID and group at the first NUL; `server/protocol.def` (`set_token_package`:
  `flags`, `TOKEN_PACKAGE_FULLTRUST`, `aumid_len`), `server/token.c` (unknown flags, a lowbox token refused),
  `server/uwp_context.c`, `uwp_context.h` (the context of an application's full-trust executable: the invoking
  application's, the record's own executable, entry point `Windows.FullTrustApplication`).
- f56c3cd6, `server/uwp_context.c` (`open_prefix_file`): a package path is walked with `openat` per component
  (`O_DIRECTORY | O_NOFOLLOW`, the file `O_NOFOLLOW`): a link in any component is refused, not only the last. No
  install root lies under a folder Wine links out of the prefix; a user who redirects AppData into a linked folder
  gets per-user packages refused (accepted in review).
- e6dccddf, `server/token.c`: an odd AUMID length is refused.
- d9e6eeb1, `include/windows.applicationmodel.idl` (FullTrustProcessLauncher), `dlls/windows.applicationmodel`
  (`fulltrust.c` new, `main.c`, `classes.idl`, `private.h`, `Makefile.in`, `appservice_link.c`,
  `appservice_private.h`), `include/wine/appservice_broker.h` (LAUNCH, LAUNCHED, at most 4 launches in flight per
  caller process), `dlls/twinapi.appcore/activation_manager.c`, `.spec`, `include/wine/appservice_host.h`
  (`WexActivateFullTrust`, `-private`).
- WineExplorer: `src/programs/appservicebroker/launch.c` (new), `catalog.c` (`catalog_find_fulltrust`), `relay.c`,
  `broker.h`, `Makefile.in`; `src/programs/wexappx` refuses a full-trust process without `runFullTrust` (as MakeAppx).
- Tests: `tests/uwp/appservice` (the companion reports its token; `ForAppAsync("client")` and the group `second`;
  `run-wine.sh` compares every line), `broker/brokertest.c` (LAUNCH: desktop refused, statuses, malformed lengths,
  the cap, parameters verbatim), `tests/uwp/u1_0/context-negatives.c` and `run-wine-packaged.sh` (full-trust
  contexts, links in a middle component, an odd length), `src/programs/wexappx/test-wexappx.sh`.

Test: wexgpo3, WoW64 build, x64 and x86: the fixture's single-declarer package 71 of 71 stable lines and the default
package 123 of 123 as on Windows (build 26300), the full-trust companions' lines included; brokertest and clienttest
ALL PASS; context negatives 94 checks; test-wexappx passes. Notepad (wexappx, framework in Program Files\WindowsApps)
starts and saves on the strict build; the Store Calculator (lab copy, U1 guest, candidate b14's server with the
walk) installs through wexappx and starts drawn.

## win32u, winewayland.drv: BNPAD-44 lock diagnostic (Wine branch `claude/bnpad44-lock-diag-1226`, 2026-12-14)

A diagnostic, not a behaviour change, always compiled in and always on (no environment switch). Notepad's startup hang
(BNPAD-44) leaves two threads in `NtUserSetWindowPos`; whether one waits on a window surface lock or on the driver's
`win_data_mutex` that the other holds was not known. `window_surface_lock` (`dlls/win32u/dce.c`) now tries the lock
first, then waits with a 10 s timed lock, and on a timeout logs one `ERR` line for that waiter: the waiter's thread id
and function, the owner's thread id and function, the window, the surface locks each of the two threads holds, and the
count of records dropped for lack of room. It then takes the lock as before, so the wait is unchanged. The owner is
recorded in a table of 64 slots (thread, window, function) under one mutex; `window_surface_lock` is a macro that passes
`__func__`, and the new `window_surface_diag_held` (`include/wine/gdi_driver.h`) lets the driver add the same list to
its own report. `win_data_mutex` in `dlls/winewayland.drv/window.c` gets the same treatment (`win_data_lock`,
`win_data_unlock`, `wayland_win_data_get` records the calling function). Nothing is logged unless a wait reaches 10 s.

Cost, B136 VM, x86_64, `user32:msg` wall time with the diagnostic against the same tree without it: 92 and 97 s with,
95 and 138 s without (the second without-run was slowed by the VM, which stalls under host load; two pairs, no
difference beyond that noise). Notepad (UWP agent, wexgpo3, Wayland driver with labwc, 5 alternating launches per build, 3d560a20 against
3404b81c5db): launch to first text median 2996 ms against 2991 ms (spreads 110 and 49 ms), tab strip to text 527 ms against
530 ms, no BNPAD-44 lines and the same 16 err lines on both builds.

Result so far: 16 runs of `user32:win` (x86_64 and i386, baseline and batch 1227) hung 8 times in
`test_layered_window_threads` (the BINT-13 watchdog) and the diagnostic printed nothing, but those runs set
`WINEDEBUG=-all`, which also switches off `ERR`, so they say nothing about the locks (use `WINEDEBUG=err+all` or the
default). A stack capture of one such hang (gdb batch at 34 s of silence on the log, futex words read from memory) shows
two pthread mutexes taken in opposite order by the test's main thread and a window thread: an AB-BA deadlock, not
yet named by function (see the capture rerun with `ERR` enabled).

## winewayland.drv: a window surface flush waits at most one second for win_data_mutex (B282, BNPAD-44, Wine branch `claude/bnpad44-lock-order` 2ceda660b5b, 2026-12-14)

`dlls/winewayland.drv/window.c`, `window_surface.c`, `waylanddrv.h`. A lock inversion hung `user32:win`
(`test_layered_window_threads`, 6 of 8 runs on 3d560a20 on the B136 VM, 2 of 8 on batch 1227) and is the BNPAD-44
pattern. win32u flushes a window surface under the user lock: `update_surface_region` holds the window (`get_win_ptr`)
while `window_surface_set_shape` ends in `window_surface_flush`. The driver's flush then takes `win_data_mutex`
(`get_window_surface_contents`, `set_window_surface_contents`; both are upstream helpers, Wine commits 5a36121e6a6 and
fdb98473e54). On the window's own thread `WAYLAND_WindowPosChanged` holds `win_data_mutex` and calls into win32u
(`NtUserGetWindowLongW`, `NtUserGetProp`, ...), which takes the user lock. One thread holds the user lock and waits for
`win_data_mutex`, the other the reverse. Stack capture (gdb, futex words read from memory, frames resolved against
/proc/pid/maps) and the BNPAD-44 diagnostic's ERR line name both edges (see the diagnostic's entry).

The two flush helpers now take `win_data_mutex` with a one-second timed lock (`win_data_lock_wait`, `FLUSH_WAIT_MS`) and
on a timeout return FALSE with a `WARN` ("win_data_mutex busy for 1000 ms, not flushing window ..."); `get_window_surface_contents`
returns BOOL and fills the buffer. A failed flush leaves the surface's bounds (they are only reset when the flush
succeeded), so the next flush draws them. The bound is a deadlock breaker, not a contention policy; it does not remove the
inversion: a stall still costs one second with the user lock held, so every thread of the process that needs the user
lock waits that second. `pthread_mutex_timedlock` is only reached after `pthread_mutex_trylock` failed, and `trylock`
of a recursive mutex succeeds at once for the owner, so a flush that already holds `win_data_mutex` re-enters without
waiting. Not done: the real fix, an hwnd to reference-counted `wayland_surface` registry so the flush needs no
`win_data_mutex` (the commit path uses the surface's lifetime, which `win_data_mutex` protects).

Test, B136 VM, batch 1227 plus the diagnostic plus this change (the skip WARN names the waiter's thread and function and
the holder's thread, function and window), `user32:win`, `WINEDEBUG=err+all,warn+waylanddrv`: x86_64 4 runs and i386 4 runs,
0 hangs in 8 (baseline 6 of 8 hung), no BNPAD-44 line. 9 skip WARNs in 5 of the 8 runs, and every one names a holder in
`WAYLAND_WindowPosChanged` on another thread (the test's layered-window thread, or the main thread when a window thread
flushes) for the same window: the cycle, broken after one second, and no skip from a long hold without a win32u call.
Not run: Notepad on this exact head with the WARN change (the UWP agent ran it on 2ceda660b5b: 0 busy WARNs, no hang),
the other Wine tests.

## App services: an open is answered once the provider accepts it (batch 1230, 2026-12-14)

`docs/uwp/APP_SERVICES.md` §2 (Accept). Wine branch `claude/appsvc-accept` (on `claude/appsvc-fulltrust` d9e6eeb1),
WineExplorer `claude/uwp-appsvc-accept` (on `claude/uwp-xaml-bgactivated`, which is on phase 5), uno-uwp
`wex/appsvc-accept` (XamlShim 0.3.14).

- `include/wine/appservice_broker.h`: message kind `ACCEPT` (provider to broker, once per connection).
- `include/wine/appservice_host.h`: `WexAppServiceAccept` (windows.applicationmodel), `WexBackgroundActivationDeferAccept`
  and `WexBackgroundActivationAccept` (twinapi.appcore), all `-private`.
- `dlls/windows.applicationmodel/appservice_link.c`, `appservice.c`, `appservice_private.h`, `.spec`: a provider's end
  sends `ACCEPT` once, when its host accepts it or when the host callback returns; the link's control wait is 75 s (an
  open may now wait 60 s at the broker).
- `dlls/twinapi.appcore/appservice_task.c`, `.spec`: the accept right before `BackgroundActivated` is raised, unless the
  XAML component deferred it and accepts once `App` exists.
- WineExplorer `src/programs/appservicebroker/relay.c`, `broker.h`: `OPENED` waits for `ACCEPT` (or the provider's first
  message on the connection); the provider closing or going first, or 60 s from the `OPEN` without it, answers
  `AppUnavailable` (Windows: 60 s for a provider whose `App` constructor does not return).
- Tests: `broker/brokertest.c` (an open waits for a late accept; a provider that closes before it accepts gives
  AppUnavailable), `xaml/` (timing mode, `expected-windows-timing.txt`; `known-wine.txt` empty).

Test: wexgpo3, WoW64 build, x64 and x86: brokertest ALL PASS (the late accept answered after 2.0 s, the refused open
AppUnavailable), clienttest ALL PASS, the fixture's single-declarer package 71 of 71 stable lines and the default
package 123 of 123 as on Windows, the XAML probe with the released XamlShim 0.3.14 38 of 38 with no known
differences (Broken's open AppUnavailable, its process gone).


## App-model policy by package, and a DispatcherQueue on a view's thread (the Store, 2026-12-15)

`docs/uwp/STORE_APP.md` ("Phase 6"). Wine branch `claude/appmodel-policy` (on `claude/appsvc-accept` 73a752da).

- `dlls/kernelbase/main.c` (148a4bc7): `AppPolicyGetWindowingModel` and `AppPolicyGetThreadInitializationType` answer by
  the token's package context (`TokenWinePackage`): Universal and InitializeWinRT for an application of a package whose
  entry point is its own, ClassicDesktop and None for a full-trust process (`Windows.FullTrustApplication`), a
  partial-trust Win32 application and an unpackaged program. The pseudo handles of the current tokens stand for the
  process, whose answer is remembered. Stock Wine answered ClassicDesktop and None for every process (FIXME stubs).
- Measured on Windows 11 (the Store, black box, `wintrace` on the exports): Universal (1) and InitializeWinRT (1).
- Why: told it was a desktop program, the Store acted as its own desktop extension and opened
  `StoreDesktopExtension-AppService` before `Application.Start` (a 60 s wait, then the open failed).
- `dlls/windows.ui/window.c` (4b06de0d): the thread of a view's CoreWindow gets a `DispatcherQueue`
  (`CreateDispatcherQueueController`, current thread, no COM) unless it has one; the window keeps the controller. Not for
  the hidden window of a XAML Islands thread. Why: on Windows `DispatcherQueue.GetForCurrentThread` is not null on a
  CoreWindow thread; the Store ended itself (`ExitProcess(0)`) without one.
- Tests: `dlls/kernel32/tests/version.c` (28a17a59, `test_app_policy_unpackaged`).

Test: wexgpo3, WoW64 build, x64 and x86: kernel32:version 558 tests, 0 failures; the app-service suite on the same build
(brokertest, clienttest, the fixture's single-declarer and default packages, the XAML probe with the released XamlShim
0.3.14) all pass. The Store now runs `Application.Start`, is activated and stays up; it stops in its `App` constructor
(XamlShim). The Calculator was not run on this build.

## winewayland.drv: the layers of a window follow its client surface in the subsurface stack (BINT-22, 2026-12-14)

`dlls/winewayland.drv/wayland_layer.c`, `wayland_surface.c`, `waylanddrv.h`; Wine branch `claude/bint22-layer-order`
(4760c8dc76f, on `claude/bint20-subsurface-order`). With `WINE_EXPERIMENTAL=dcomplayers` the DirectComposition layers of a
window are subsurfaces that `wayland_layer_commit` placed above the target's client surface once per DComp Commit.
BINT-20's `wayland_surface_restack_subsurfaces` orders only client surfaces, child windows and owned popups, so after a
Win32 z-order change a raised window's client surface moved above the other window's but its layer stayed below the other
window's layer. Each layer now records its place in the last commit (`order`); the restack asks `wayland_layers_stack` for
the layers of each window (the ones that are subsurfaces of the toplevel's surface, in that order) and adds them right
after the window's client surface. Nothing changes when the flag is off (no layers).

Test (`scripts/island-backdrop-probe.cpp`, `ISLAND_ZORDER=1`, B136 VM, shell session): the 1228 head fails with the flag
on at both widths (top [red, red, red, red], Win32 says green at step 2); with this change flag off PASS and flag on PASS
at x86_64 (2 clean runs, plus a first run that crashed with no log and was not repeated in 3 tries) and i686. Popup cases
(`ISLAND_POPUP=1/2`, flag off, both widths): PASS, as on the 1228 head. Wine tests against the 1228 head, same VM,
`WINEDEBUG=err+all,warn+waylanddrv`: `user32:msg` 190 failures at both widths and `win32u` 4 failures, identical on both
builds; `user32:win` 21 / 16 failures on this change against a watchdog hang (19 tests) on the 1228 head x86_64 and 13
failures i386, the known BNPAD-44 noise (neither build has B282's flush bound); no BNPAD-44 line, no skip WARN. The i386
runs are the 32-bit regression.

Not run: Notepad, a flag-on popup case, a DComp application with more than three layers or layers on child windows.

## win32u: apply_window_pos sets the surface shape and clip with the user lock released (B283, 2026-12-15)

`dlls/win32u/window.c`, `dce.c`; Wine branch `claude/b283-surface-region-2` (aea9015bd1d, on development 0b010a30).
`apply_window_pos` held the WND pointer (the user lock, recursive) while `update_surface_region` set the window surface's
shape and clip, and both flush the surface into the driver; the Wayland driver's flush takes `win_data_mutex`, which its
window thread holds across calls that take the user lock (BNPAD-44, B282). `update_surface_region` is split:
`get_surface_region` reads the regions under the pointer and takes a surface reference, `apply_surface_region` sets shape
and clip on the referenced surface and drops the reference. `apply_window_pos` applies after its `release_win_ptr` and after
`register_window_surface` (the regions are applied before the registration in the first attempt, which hung, see
`docs/B283_WIN_DATA_LOCK_DESIGN.md`); other callers use `update_surface_region`, which does both. The surface's own lock
covers shape and clip. `register_window_surface` checks under `surfaces_lock` that the surface to remove is in the list and
the one to add is not, and skips the operation with a WARN (once) otherwise, so that a list operation cannot fault with
`surfaces_lock` held. B282's 1 s bound and its WARN stay as the fallback.

Test, B136 VM, lab build of a9008533 + BINT-22 + this commit (development 0b010a30 is that plus the 1230 batch's app-service
part, no win32u change), `WINEDEBUG=err+all,warn+waylanddrv`: `user32:win` 8 runs per width, 0 hangs, 0 `not flushing window`
WARNs (a9008533 + BINT-22: 7 in 4 x86_64 runs), 0 guard WARNs, failures 13 to 20; `win32u` 4 failures and `user32:msg` 190 at
both widths (as before); island probe flag off and on and popups 1 and 2 (flag off) pass at both widths. The first attempt
hung `user32:win` in 8 of 16 runs: `surfaces_lock` left locked by a fault in `register_window_surface` (stack captures and a
diagnostic that logged "old surface is not registered"). The 32-bit runs are the i386 ones.

Not run: Notepad, a build on development 0b010a30 itself, other drivers (x11, macdrv: the change is in generic win32u code).

## winewayland: a window wider or taller than its screen-cropped buffer is not missing its content (B288, 2026-12-15)

`dlls/winewayland.drv/wayland_surface.c`, `waylanddrv.h`, `window.c`, `window_surface.c`; Wine branch
`claude/b288-surface-width-2` (a12f12f2fb6, on batch 1232's f9ce7c1f).
win32u crops a window surface that is larger than the virtual screen (`get_surface_rect`), so the buffer the Wayland
driver attaches is smaller than the window rect (a 1292 wide window has a 1280 wide buffer), and
`wayland_surface_attach_shm` keeps `content_width/height` at the buffer's size. `wayland_surface_ensure_contents` compared
them with the unclamped window rect: never equal, so every DComp Commit (`wayland_layer.c`) and every client-surface attach
(swapchain children, `wayland_surface.c`) committed a transparent dummy buffer of the window's size over the real
contents, and the two buffers alternated on one wl_surface: the opaque client area was gone, the glass strips and the
islands (subsurfaces) stayed. The driver now records the size of the surface win32u made for the window (the rect
`WAYLAND_CreateWindowSurface` is given: cropped and rounded up to 128; `wayland_win_data.surface_width/height`, copied
into `wayland_window_config`) and compares with the smaller of the window rect and that surface; a window that only grew
has a larger surface and still gets its dummy. The size is the driver's own record, not a user call (a user-lock call
under `win_data_mutex` is the BNPAD-44 order). A height clamp alone never failed (the rect's height fits the rounded
buffer's); the trigger is a width past the output at a fractional scale with a swapchain child, as the shell's
120 to 180 conversion makes a 880x520 window (`scripts/lab/hosted-paint-150.sh`, cases h150w, h150w2). Not changed: the
viewport source is the buffer's 1280 while the destination is the window's full width (a stretch of 1%, Windows has no
crop at all); the crop itself is stock Wine's.

## B284: session 0 reaches ncalrpc endpoints in users' sessions (2026-12-15)

Design: docs/SESSION0_REVERSE_PIPES.md (draft 6). Wine branch `claude/b284-reverse-pipes` off development 0b010a30.
**Session link version 17** (`WEX_SESSION0_VERSION`; the link refuses any other version, so session 0's server and
every user's server ship together; the X frames `WEX_X_PIPE_WAIT` 19 and `WEX_X_PIPE_OPEN` 20 are new). Server
protocol unchanged. The version is also compiled into WineExplorer's `src/wex-s0-run`. A server of 17 refuses a
`wex-s0-run` of 16 with `c000000d`, so session 0's services never start. A batch rebuilds both from the pinned
header; a lab that swaps only the wineserver must swap `wex-s0-run` too (found in the C2R rerun). Stock files touched:

- `server/named_pipe.c`: in session 0, the lookup of an `lrpc\` name it lacks makes a stand-in (`pipe_reverse_lookup`)
  unless the name is session 0's (R1) or no session is linked; the stand-in's open goes to `x_pipe_open` and its
  FSCTL_PIPE_WAIT to `x_pipe_wait`. A static ncalrpc name a session 0 process creates is remembered
  (`x_pipe_remember`). The forward bridge's client end is split into `pipe_bridge_request_ok` (B164's refusal) and
  `pipe_bridge_client` (shared by both directions); `pipe_bridge_find` and `pipe_bridge_accept` take the direction
  (C2: one accept path), and a stand-in is never bridged on to a third server.
- `server/mapping.c`, `server/file.h`: `get_process_image_fd`, the main exe's file (R1 records the image's Unix path).
- `server/registry.c`: the remembered set's key `HKLM\System\WineExplorer\Session0LrpcNames` (SYSTEM and
  Administrators only), its find/add/remove helpers, a save within a second of a change.
- `server/session0_xpipe.c` (new), `server/Makefile.in`: session 0's side (the set, the queries with their 1 s cache,
  the opens held 5 s for the opener's next open, which takes the held end only with the same access, quality of
  service and token description, byte for byte, as the reviewer's R1 asks; the 5 s reply timeout) and a user's server's side (`x_pipe_serve`:
  `link_bound_token`, a socket pair, `pipe_bridge_accept` reversed, the reply with one descriptor).
- `server/session0_x.c`, `session0_x.h`: dispatch of the two calls, `x_peer_reply_fd`, `x_peers_list`. `x_build`
  now reads which request types carry a caller's description from a table indexed by type (`x_type_desc`), and a
  compile-time check ties its size to `WEX_X_LAST_TYPE` (new in `wex_session0.h`), so a new X type that is not added
  fails to build. A request of an unknown type, or one with a description its type does not carry, is refused with an
  `x0: err:` line instead of going out. Before, a fixed list left `WEX_X_PIPE_OPEN` out and its description went with a
  `desc_size` of 0, so every reverse open was refused as malformed.
- Session 0 opens on a user's endpoint while no instance is free there (none listening yet, or all connected) as a
  local wait does: the opener's FSCTL_PIPE_WAIT stays pending and a server timer sends the OPEN again every 100 ms,
  all inside the open's one 5 s window, each OPEN an X call under the peer's in-flight cap. The opener's wait ends
  by the outcome (design A3): success for a connected end or a denial (the next open gets it), error 2 for a name
  not found, a timeout when no instance came free.
- `server/session0_xproc.c`: B216's `struct x_launch` is R2's table (`x_launch_session_of`; the record lives until
  the launcher ends, launches again, or the session's link goes).
- `server/session0.c`, `session0.h`, `include/wine/wex_session0.h`: the declarations, version 17, the two frames.

Test: suite section `s0_reverse` (T1-T9, T4b), probe `scripts/b284-reverse-probe.c`.

## B293 to B298: primary groups and LocalSystem's token as on Windows (2026-12-16)

Found while classifying `advapi32:security` in session 0. Measured on Windows 11 (accounts) and on Windows 10 in a
LocalSystem service, 64- and 32-bit with the same result. Wine branches `claude/b294-domain-sid` (B294 and the test
crash) and, on top of it, `claude/b293-system-token`. Server protocol unchanged. Stock files touched:

- `server/token.c`, `server/security.h`: `server_users_sid`, RID 513 of the domain of the server's user, in place of the
  fixed `S-1-5-21-0-0-0-513` for local accounts too (it is still the one without the accounts map); LocalSystem's primary
  group is SYSTEM (B295); its linked token query fails with `STATUS_NO_SUCH_LOGON_SESSION` (B296).
- `server/process.c`: the default process descriptor's group and first ACE use the same group.
  Nothing is migrated: no default DACL names the old group, so only a program that wrote an ACE for its own primary group
  is affected (such an entry, in a stored file descriptor or in the registry, no longer matches).
- `server/object.c` (`set_sd_defaults_from_token`): the generic rights of a default DACL are mapped with the object's
  own mapping, the rights a process or thread implies included (not inherit-only entries), and a token without a
  default DACL gives a NULL DACL; it crashed the server (B297).
- `dlls/ntdll/unix/security.c`: `TokenLogonSid` gives `STATUS_NOT_FOUND` when the token has none (B298);
  `dlls/wow64/security.c` returns its size, 0.
- `dlls/ntdll/loader.c` (`elevate_token`): nothing to do when there is no linked token.
- `dlls/advapi32/security.c` (`LookupAccountSidW`): RID 513 of the caller's own machine SID is the computer's "None".
- `dlls/kernelbase/security.c` (`GetWindowsAccountDomainSid`): only `S-1-5-21-a-b-c[-...]` has an account domain;
  `ERROR_NON_ACCOUNT_SID` for the others, the size untouched (B294).
- `dlls/advapi32/tests/security.c`: tests for these; `test_token_label` no longer uses a linked token that is not there.

Baseline of `advapi32:security` for later runs: `docs/probe-results/advapi32-security-baseline-20261216.txt`.

Suite: `s0_token` (`st_primary_groups_and_the_system_token_are_as_on_windows`) and `dom_logon`, probe mode
`system-tier-probe.c token`.

## sechost: access rights given as 0 in a security descriptor string (BXSRV-2, 2026-12-16)

`dlls/sechost/security.c` (`parse_ace_rights`): fails only when nothing could be read as a right, not when a number is 0, as on
Windows 11. Wine branch `claude/bxsrv2-sddl-zero-rights`. Test: `test_ConvertStringSecurityDescriptor` in `advapi32:security`.
