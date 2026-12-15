# B283: removing the user lock / win_data_mutex cycle (design note, no code yet)

Status: proposal for review. B282 (Wine `claude/bnpad44-lock-order`, shipped in batch 1229) bounds the wait; this note is
about removing the cycle so the bound never fires. Facts below were read from Wine `70ffa528dca` (1229 + BINT-22) and the
stack captures of the BNPAD-44 hangs (batch 1227 + diagnostic, `user32:win`).

## The cycle

- Window thread: `NtUserUpdateLayeredWindow` -> `apply_window_pos` -> `WAYLAND_WindowPosChanged`, which holds `win_data_mutex`
  and calls win32u (`NtUserGetWindowLongW`, `NtUserGetProp`, `NtUserGetForegroundWindow`, ...). Every such call takes the user
  lock (`user_lock`, sysparams.c, recursive, per process). It does not hold the user lock itself, so it waits.
- Other thread: `NtUserSetWindowRgn` -> `set_window_pos` -> `apply_window_pos` -> `update_surface_region` (window.c:2236),
  which holds the WND pointer (= user lock) while it calls `window_surface_set_shape` / `window_surface_set_clip`. Both end in
  `window_surface_flush` -> the driver's `wayland_window_surface_flush` -> `get_window_surface_contents` /
  `set_window_surface_contents`, which take `win_data_mutex`.
- Order of the two: user lock -> win_data_mutex (flush) against win_data_mutex -> user lock (driver callbacks).

Which side is the outlier. Two other flush call sites in win32u were read and both take a reference
(`window_surface_add_ref`), `release_win_ptr`, then flush: the helper at window.c:455-466 and `expose_window_surface`
(window.c:~2690). `update_surface_region` is the only one found that flushes with the WND pointer held. Not read: the flush
in `NtUserUpdateLayeredWindow` (window.c:~3010) and `flush_window_surfaces`, which holds `surfaces_lock`, a different lock
(see the open points). Of the driver
side, the NtUser calls under `win_data_mutex` are partly upstream (`NtUserGetWindowLongW` in `wayland_win_data_get_config`
2023, `NtUserGetForegroundWindow` 2024) and partly ours (`NtUserGetProp` for the native/host props, 76 NtUser calls in
`wayland_wex.c`, 26 in `wayland_surface.c`, BINT-20's restack with `NtUserBuildHwndList` / `NtUserGetWindowRelative`).

## What a skip costs today (B282)

A flush that skips returns FALSE with the surface bounds kept, so the next flush covers it, but nothing triggers that next
flush: a window that does not repaint again keeps stale pixels. 6 skips in 3 `user32:win` runs on the 1229 head (x86_64) and the
user lock was held for 1 s each time (`FLUSH_WAIT_MS`). So the bound is a safety net with a visible cost, not a free one.

## Option (a): the flush reaches the surface without win_data_mutex (hwnd -> refcounted surface registry)

- Locks: registry mutex (leaf) to find and reference the entry; a per-surface mutex for the flush's reconfigure / attach /
  commit; the user lock is already held by the caller. Order: user lock -> registry (leaf), user lock -> surface mutex.
- The cycle only goes away if no code holds the surface mutex while waiting for the user lock. The flush path itself calls
  win32u (`wayland_surface_reconfigure` -> monitor info / layered attributes, BINT-20's restack) and the window thread mutates
  the same surface fields (`wayland_win_data_get_config`, role changes, the wex update, configure handlers), so every one of
  those sections needs the surface mutex and must keep NtUser out of it: the audit of (b), moved from "win_data_mutex" to
  "surface mutex", plus a new registry that has to be kept in step with `wayland_win_data_create/destroy` and the window
  thread's surface replacement (excluded at surface level: the registry holds a reference, the replaced surface is marked dead
  under its mutex, a flush that finds it dead returns FALSE).
- Races: surface replaced during a flush (flush holds a reference and the mutex, finds it dead or live), window destroyed
  during `WindowPosChanged` (entry removed first, flush gets nothing, returns FALSE), window_contents buffer (the registry
  entry would have to own it or share it with `win_data`).
- Stock change: large (new registry, a second lock in every surface mutation, touches `window.c`, `window_surface.c`,
  `wayland_surface.c`, `wayland_wex.c`, `wayland_layer.c`). Upstream and winex11 have no such registry.

## Option (b): the driver's win32u calls move out of win_data_mutex

- Locks: nothing new. The rule becomes: win_data_mutex is a leaf below the user lock, no NtUser call while it is held.
- Races: none new, but every value read beforehand can be stale by the time the lock is taken (style changes between the read
  and the use); `WindowPosChanged` is called with the new state already in win32u, so reading before the lock is the same data
  except for concurrent changes by other threads, which `win32u` itself does not exclude either.
- Size: not small and not stable. About 100 NtUser calls are reachable under the lock (counts above), many in
  `wayland_wex.c` as `NtUserGet/Set/RemoveProp` (58). Each needs a prefetch struct or a re-ordering, and any new NtUser call
  added later under the lock brings the cycle back unseen (a one-line regression). winex11 does this for the top of
  `X11DRV_WindowPosChanged` (it reads `GetWindowLongW` styles before `get_win_data`), not for the whole function, and its flush
  (`x11drv_surface_flush`) does not take the window data lock at all: it uses the X window stored in the surface. So winex11
  avoids the cycle by (a)-like means (the surface carries what the flush needs), not by (b).

## Option (c), proposed: win32u flushes after releasing the user lock

The upstream pattern: take a reference to the surface, release the WND pointer, then shape / clip / flush. Applied to
`update_surface_region` only:

- the region and shape are computed under the WND pointer as today (they read win32u state);
- `window_surface_add_ref( win->surface )`, `release_win_ptr`, then `window_surface_set_shape` / `window_surface_set_clip` and
  the flush on the surface, then `window_surface_release`.
- Locks: no new lock. Order after the change: user lock released before the surface lock and the flush; the surface lock
  (`window_surface_lock`) is already taken after the user lock in `get_dwm_backdrop`'s comment and nothing takes it first.
- Races: the window's surface can be replaced or destroyed between the release and the flush: the reference keeps the object
  alive, and a replaced surface is flushed once for nothing (its `window_surface_flush` on a surface that is no longer the
  window's is what `NtUserExposeWindowSurface` already does); a shape computed for a window that changed again is overwritten by
  the next `update_surface_region`, as today between two calls.
- Stock change: about 10 lines in one win32u function; no driver change. Stock Wine's other flush sites already do it.
- Not fixed by this: a flush with the user lock held from a path not yet read (to be audited: `window_surface_set_layered`
  and the dpi surface's shape change at dce.c:210-217 run under the same call chain), and `flush_window_surfaces` taking
  `surfaces_lock` around the flushes (the driver would take `win_data_mutex` under `surfaces_lock`; the window thread takes
  `surfaces_lock` in `register_window_surface` from `apply_window_pos`, not under win_data_mutex as far as read, to verify).

## Recommendation

(c) first, with the B282 bound and its WARN kept as the fallback (as asked), measuring skips. If skips remain, they name the
remaining path (the WARN already names the holder) and that path is fixed the same way, case by case, or by (b) for the one
holder. (a) is the heaviest and still needs (b)'s audit; (b) alone is a standing rule nothing enforces.

## Tests (acceptance)

1. `user32:win`, B282 bound left in, `WINEDEBUG=err+all,warn+waylanddrv`: count of `not flushing window` lines per run:
   0 in N runs (N = 8, both widths) where the 1229 head has about 2 per run (6 in 3 x86_64 runs, 0 in 3 i386 runs).
2. BINT-20/22 island probe flag off and on, popup cases, both widths (as the 1230 gate).
3. A Notepad start check by the UWP agent; `user32:msg` and `win32u` unchanged against the 1228/1229 numbers.
4. 32-bit: the i386 runs of the same set.
5. The win32u change gets a STOCK_CHANGES entry; the B282 entry notes the bound is now a net that does not fire.

## Open points for the review

- Does a window with a pending shape change need the flush before `apply_window_pos` returns (an ordering the callers rely
  on)? From the code, `window_surface_set_shape` only updates the shape and bounds under the surface lock before the flush; the
  flush itself is not needed for correctness of the shape.
- `flush_window_surfaces` / `surfaces_lock` ordering (above).
- Whether other drivers (x11, null, android, macdrv) see a behaviour change from flushing slightly later: the flush stays in the
  same thread, same function, after the unlock.

## Audit before the code (Wine `a9008533` / `70ffa528dca`)

Callers of `window_surface_set_shape`, `window_surface_set_clip`, `window_surface_flush`, `window_surface_set_layered`, and
which hold the user lock (a WND pointer, `get_win_ptr`, takes `user_lock`, which is recursive per process):

| site | user lock held? |
| `update_surface_region` (window.c) set_shape, set_clip x3 | yes: its own pointer, **and** `apply_window_pos`'s (see below) |
| `present_client_surfaces` -> `update_surface_region` (window.c:~481) | no pointer of its own; the caller may hold one (not traced: GDI-present windows only) |
| helper at window.c:455-466, `expose_window_surface` | no: reference, `release_win_ptr`, then flush |
| `NtUserUpdateLayeredWindow` (window.c:~3010) | no: `apply_window_pos` has returned, no pointer held; only the surface reference |
| dpi surface flush path, dce.c:168/210-217 (set_clip, set_shape, set_layered, flush on the target surface) | inside a flush of the dpi surface, so as its caller |
| `flush_window_surfaces` (dce.c:950, from `NtUserEndPaint` and the message loop) | no WND pointer; holds dce.c's `surfaces_lock` |
| `window_surface_set_layered` (window.c:2440, 3007) | no flush in it |

Correction to the proposal above: calling `release_win_ptr` inside `update_surface_region` is not enough. It is called from
`apply_window_pos` (window.c:2562) while `apply_window_pos` holds its own pointer on the same window since line 2504, and the
lock is recursive, so the inner release leaves the user lock held. The fix is to read the regions under the pointer
(`get_surface_region`) and apply them (shape, clip, the flush inside them) after `apply_window_pos`'s `release_win_ptr`
(`apply_surface_region`). Inside `apply_window_pos`'s locked region (2504-2593) no other surface flush and no driver callback runs
(`WindowPosChanged`, `MoveWindowBits` are called after the release).

`flush_window_surfaces` and `surfaces_lock` (the one in dce.c; window.c has a second, separate static `surfaces_lock`):
the driver's flush runs with dce.c's `surfaces_lock` held and may wait up to 1 s for `win_data_mutex`. For a deadlock it would
need a thread that holds `win_data_mutex` and waits for `surfaces_lock`, or that holds the user lock and waits for it. The takers
of dce.c's `surfaces_lock` are `register_window_surface` and `flush_window_surfaces`. `register_window_surface` is called at
window.c:2598 and 5951 after `release_win_ptr`, and at 6134 from the destroy list with no pointer; and the driver's
`NtUserSetWindowPos` calls (`wayland_wex.c:777`, `wayland_zones.c:271`) run with `win_data_mutex` released. So no such thread was
found: the contention case is a stall of window creation/destruction for up to 1 s, not a cycle. `flush_window_surfaces` is not
changed.

Remaining exposure: a win32u path that calls a driver entry point that takes `win_data_mutex` with the user lock held
(none found in `apply_window_pos`; not audited elsewhere). The skip counter (the B282 WARN lines) measures it.

## What the first implementation got wrong, and what stays open (2026-12-15)

The first commit applied the regions after `release_win_ptr` and before `register_window_surface`. `user32:win` hung in 8 of
16 runs (the watchdog "the window's thread is stuck" after 19 tests). Cause, from stack captures and two throwaway
diagnostics: dce.c's `surfaces_lock` (a plain, non-recursive mutex) stayed locked. In the gap another thread's
`apply_window_pos` on the same window (a layered window's thread, `NtUserUpdateLayeredWindow`) replaced the window's
surface and registered it, so `register_window_surface( old, new )` of the first thread removed a surface that was no
longer in the list; `list_remove` faulted with the lock held and nothing released it; every later `flush_window_surfaces` and
`register_window_surface` then waited for good. Before the change the flush ran under the user lock, which kept the two
threads apart.

Changes after that: (1) the regions are applied after `register_window_surface`, so the new surface is in the list before the
flush lets another thread in; (2) `register_window_surface` checks the list for both surfaces under the lock and skips the
removal or the addition with a WARN (once) when the surface is not in the state expected, so that no list operation on a
stale surface can fault with the lock held.

The gap between `release_win_ptr` and the flush stays: another thread can replace the surface after the first thread has
registered its own. Flushing the shape and clip onto a surface that has just been replaced is harmless, with these limits:
the reference keeps the object alive; `window_surface_set_shape` and `window_surface_set_clip` only change that surface's own
shape, clip and bounds under its own lock, so nothing is written onto the new surface (the thread that replaced it computes
and applies the regions of its own surface in its own `apply_window_pos`); the flush then hands the old surface's pixels to
the driver, which the Wayland driver commits to the window's current Wayland surface until the new surface's own flush
follows. That brief stale frame is what `expose_window_surface` and the helper at window.c:455-466 already allow, they too
flush a referenced surface after `release_win_ptr`. Not tested separately: a window whose surface is replaced by another
thread during the flush on purpose. The 16 `user32:win` runs of the final build (the test's layered-window threads do replace
surfaces) had 0 hangs and the guard's WARN did not fire; the same 16 runs on the build with the reorder and a diagnostic of
the same check also logged nothing.
