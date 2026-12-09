# Hosted-window scale change: atomic transaction or compositor-computed layout (D6 design note)

Status: design note only, nothing implemented. Written for the D6 work (`WAYLAND_PER_MONITOR_DPI.md`), after BINT-2
(`KNOWN_BUGS.md`). Prior art: `GRAPHICS_PRIOR_ART_AUDIT.md`. Rule applied: shared core with thin shims (what is
Windows semantics lives in win32u/Explorer for every backend; what is Wayland protocol lives in the compositor).

## The problem

A hosted native client (foot in a Wine frame) has three actors when an output's scale changes: the shell converts the
frame (`scale_window_inner`, or `WM_DPICHANGED` with `waylanddpi`), wexcomp runs a layout transaction for the native
surface (`wex_scene_reconfigure`, `resize_ack`, 2 s `resize_timeout`), and the client may change its own size (a
terminal re-snapping to its cell grid). The shell has to infer the window's intended size from sizes it observes, and a
client's own change cannot be told from the user's or a program's. BINT-2 was exactly that: the first conversion started
from the re-snapped size. Fixed for the legacy path by a baseline seeded at placement; the cause of the confusion is
still there.

## Option A: atomic transaction (sway)

wexcomp opens a transaction when the scale changes: it sends the native client a configure with a serial, waits for
the answer by serial (sway: 200 ms timeout), and applies the new frame and the new native box together; an answer of
another size is centred or clipped, never followed. Rules from the prior-art audit: one request in flight, serial and
scale in every message.

- Pro: no intermediate state is ever drawn; the timeout is the compositor's, so a client that never answers (BINT-1)
  costs a bounded wait; answers by serial remove the "client-made versus answer" guess for everything that happens
  during a transaction.
- Con: all of it is Wayland-only code in wexcomp, which cannot hold the intent (a device-independent size) unless the
  shell sends it with the request, so the protocol (`wex-scene`) grows a scale request carrying the intended client
  size. Without that, the compositor just orders the same wrong guess better.

## Option B: compositor-computed layout (Mutter, `WM_DPICHANGED`)

The intent is a device-independent client size kept with the window; on a scale change the new layout is computed from
that size and the new frame metrics once, and handed to whoever places the frame as a suggested rectangle: Mutter
rescales its own rectangles once and a client's answer never rewrites them; Windows sends `WM_DPICHANGED` with the
suggested rectangle and the window takes it.

- Pro: this is the shared-core shape. The intent already has a home in `waylanddpi` (`lw->intended` in
  `wexshell/linux_windows.c`, the suggested rectangle in `host_proc`), and win32u owns `WM_DPICHANGED` for every
  backend, so X11 and a future backend get the same behaviour with no change in the compositor.
- Con: it needs a rule for a change the native client makes by itself (D6 adopts it as a Win32 request). The wire cannot
  say "snap" from "resize", so a terminal's re-snap becomes the new intent. With `waylanddpi` and `RESNAP=1` the frame
  comes out 403 px wide instead of 360 (`wayland-scale-cycle.sh`), by that rule; real foot, 4 runs x 3 cycles, did not show
  it. D6 must either accept it, adopt only a change larger than a snap tolerance (what the legacy path does, 15% or
  24 px), or take a hint from the client (a terminal marks its size increments with `xdg_toplevel` size limits or
  not at all; not reliable).

## Recommendation

B's ownership with A's transaction mechanics. The intent (device-independent client size) stays in win32u/Explorer, where
the Windows rule lives for every backend; the suggested rectangle goes to the frame as in `WM_DPICHANGED`. wexcomp keeps
only what is Wayland's: the serial, the acknowledgement by serial, and a bounded timeout (200 ms to a few hundred, not
2 s), with a mismatching answer clipped, not followed. The wexcomp side does not need the shell to say anything it does
not say today.

Decide before D6 starts: the tolerance rule for a client-made size change (accept, tolerance, or hint). BINT-2's
regression case (`RESNAP=1`) is the test for it: it must pass on both paths for a tolerance rule, and passes only on the
legacy path today.

## Open items for D6

- **Never drop on a timeout (BINT-3).** wexcomp now keeps a group whose native did not answer a layout transaction in
  time (a sway-like answer, clipped), but when the frame did not answer it adopts the group again (drop, configure the
  native to the frame's client box, re-create on the answer). A kept group needs the frame's margins around the box, and
  a frame that has not answered has another size or state: margins read from it made every later transaction time out
  and, once, wexcomp assert (a negative frame configure). Strict "never drop" needs the frame bookkeeping in
  `reconfigure_commit` redesigned first: the frame's extent should come from Wine's request (the frame metrics D6 sends
  with the scale), not be inferred from the frame's last matching buffer and scaled by the ratio.
- **A layout for the scale the output has left (BINT-4).** Wine can still send the client box for the old scale after the
  output changed; the transaction waits out its bound and the final state comes about 4 s after the change. With one
  owner of the scale, a layout carries the scale it is for and one for a scale the output has left is not sent.
- The client-made size rule above (`RESNAP=1`).

The 779,456 family (a native left at its 100% logical place read at 150%) was a group dropped near a scale change and
never re-adopted: BINT-3, fixed in wexcomp with the re-adoption.

## D6 follow-up 1: never drop on a timeout (design, 2026-12-07, for review)

Base: WineExplorer master 5bfdcc34, wexcomp 449fd6d4, Wine e5b64328. Branches `claude/d6-never-drop` (all three).

**What is inferred today.** `configure_foreign` carries only the client box. wexcomp guesses the frame's extent around
it: `wex_scene_reconfigure` takes the margins of the last frame size that matched a client box (`scene->frame_width`)
and scales them by the ratio of the scene's scale to the output's. Two things follow:

- A frame that lags (another scale's or state's buffer) gives margins that make the next transaction expect an
  impossible frame (1716x1036 for a maximized 1288x778, once a negative size), so `resize_timeout` cannot keep a group
  whose frame did not answer and adopts it again (`wex_window_drop_scene_recover`): the one drop left on a timeout.
- The ratio is a guess about the scale the layout is for; BINT-4 is the case where Wine's layout is for the other one.

Wine knows both exactly when it sends the layout. `wayland_wex_update_hosting` runs before the frame's buffer for the
new rectangle is attached (`set_window_surface_contents`), so the frame it is about to commit is `window.rect`'s size,
mapped to surface coordinates the same way as the client box (`map_rect_to_surface`; that is the viewport destination
the commit sets), and the scale is `window.scale`.

**Protocol (manager version 19; the request is `since="19"` on `wex_window_v1`, which takes its manager's version as
the foreign window does since D6a).** A new request `configure_foreign_frame(serial, x, y, width, height,
frame_width, frame_height, scale)`: the layout of `configure_foreign` plus the frame's logical size for it and the
scale it is for in 120ths (the encoding of `geometry_source`). Same validation and the same `configured_foreign`
reply. `configure_foreign` stays for older clients and keeps today's inference.

Versioning: the driver binds its manager at 11 on purpose (`wayland_layer.c`: "so that processes without layers do not
receive the per-frame events of version 14"), and the window object takes the manager's version, so the new request
needs a higher bind without that cost. Version 19 therefore also makes the manager's `frame` event opt-in for a manager
bound at 19 or later: one is sent only after a new manager request `set_frame_events(1)` (bindings at 14-18 keep the
broadcast, so the shell and `wayland_layer.c`'s binding at 17 see no change). The driver binds 19 when the compositor offers 19 or more and 11 otherwise (never 14-18), and
adds empty `frame` and `shell_key` handlers to its manager listener (`shell_key` goes only to the manager that called
`set_shell_keys`, but a listener must not have holes). With a compositor older than 19 it stays at 11 and sends
`configure_foreign` as today. `wex_window_v1` goes to version 19 with the request, its description saying the version
is the manager's; `set_frame_events` is idempotent and reversible (0 stops), and its description warns that a shell
rebinding at 19 or later must opt in or loses the frame events (review, versioning).

**Wine (`wayland_wex.c`, D6c's file).** With version 19 bound, `wayland_wex_update_hosting` sends
`configure_foreign_frame` with the extent taken from the rectangle the frame's viewport destination uses (`window.rect`
at 0,0 through `map_rect_to_surface`) and `window.scale * 120` rounded. Nothing else changes: the same
conditions send it, and `wex_configured` handles the reply as before.

**wexcomp rules.**

- N0, validation (review F5). An extent that does not hold the box (`frame_width < x + width` or `frame_height < y +
  height`) or a scale of 0 is treated as no extent (today's inference) and logged once per window: an extent Wine will
  never paint would only end in the timeout. The fractional-scale tolerance (`extent_tolerance`) stays: the box and the
  window are mapped separately, so a margin can be 1 px off.
- N1. A transaction's frame extent is the request's: `frame_width`/`frame_height` from it, `frame_right`/`frame_bottom`
  = extent minus the box. No ratio. With an extent known (`scene->extent_known`), `scene->frame_width`/`frame_height`
  are written only from a request (a completed or kept transaction) and from the native-size adjustments that keep its
  margins, never by `apply_ring` from the frame's current buffer (review F3: a lagging frame larger than the box
  recorded itself, the 1716x1036 case). Without the frame request, as today.
- N2. A transaction whose frame did not answer in time is not adopted again. With an extent it keeps the requested box
  and extent through its own path (review F1), not `scene_take_native_size`: `client` = the requested box,
  `frame_width`/`frame_height` = the extent, `scale` = the layout's, no clip to the frame's current size, and a foreign
  update only when the native's own size differs from the box (the shell follows the native, never a lagging frame).
  The reply is ACTIVE (review (a): `resize_finish` COMPLETE, as for a native that did not answer; no group event other
  than ACTIVE on this path, since NOT_READY reads as a drop to Wine). Without an extent, as today (adopt again).
  Added in testing (FRAMELATE at transaction 2, the restore from maximized): only an answer counts as the native's own
  size (a native the transaction did not see ready still has the previous layout's size, 1278x741 for a 240x169 box),
  and until a native commit acknowledges the layout's configure its geometry is withheld from the shell as during an
  adoption (BINT-6): the move to the kept box put the old size at the new place, untagged, and under `waylanddpi` the
  shell followed it and the restored frame came back at the maximized size. The answer is reported tagged with the
  layout's group serial; the wait's timer bounds it (reported untagged after 2 s) and a new layout ends it. The shell
  is also told when the kept box differs from the one Wine asked for.
- N3. Until the frame reaches the extent (within the tolerance), the group waits for it (`scene->await_extent`): a frame
  commit of any other size, smaller or larger (review F3), neither shrinks the box, nor records margins, nor drops the
  group. The ring is cut with every piece clipped to the frame surface's rectangle (review F2: a piece reaching past
  the frame's buffer would give wlroots a source box outside the texture), so a frame smaller than the box shows what
  it has. The wait is bounded by its own timer (review (b), F4), 2 s from the timeout, that fires whether or not the
  frame commits (a hung program commits nothing): it logs and falls back to the clip (`scene_take_native_size`), and
  adopts again only when nothing fits. The state and the timer are cleared by the next transaction, a drop, an
  adoption, an uncommit and the frame reaching the extent; the timer's source is removed in `wex_scene_destroy`; it is
  separate from `keep_timer` (the maximized-state cap).
- N4. What still ends a group: the native's buffer or decorations going away, an uncommit, a native that does not
  answer an adoption (BINT-3), and N3's bound when nothing fits. Those are not timeouts of a layout.

**Test (review F6).** Ignoring the frame's commits in the scene logic would not make a frame late (wlroots still
applies them to `surface->current`), so the hooks move time instead. `WEX_TEST_FRAME_LATE=N` fires the Nth layout
transaction's timeout a few milliseconds after its configure: the frame's real commit then arrives after the timeout
and goes through N3 (the native usually times out with it). `WEX_TEST_FRAME_STUCK=N` also makes N3 ignore the frame
after that timeout, so the 2 s bound fires, logs and clips. `wayland-group-drop-cases.sh FRAMELATE=1` (and
`FRAMESTUCK=1`) run points 1-10 in both modes and assert no "adopted again" line and the right end geometry; the
existing suite (forced drops, SNAP=7, NOACK, MINDROP) and the baselines must still pass, and a run with the Wine change
but the old wexcomp (18) passes the baselines (compatibility). The native is a Wayland client, so the 32-bit
regression check is the usual suite.

**Not in this item.** BINT-4 uses the request's scale (follow-up 2: a layout for a scale the output has left is not
run); the RESNAP rule is follow-up 3. Both come with their own designs after this one.

## D6 follow-up 2: a layout for a scale the output has left (BINT-4) (design, 2026-12-07, for review)

On follow-up 1 (`configure_foreign_frame` carries the scale the layout is for). No protocol or Wine change.

**What happens.** The output's scale changes (150% to 100%) while a hosted frame is maximized. wexcomp tells the frame
its new scale (`wlr_fractional_scale_v1_notify_scale`, `view_adjust_for_layout_change`), but Wine can send one more
layout made at the old scale before it has processed that (the 150% maximized box 853x496 after the output is at
100%). Today that runs a transaction whose frame never answers: the frame is at its 100% maximized size and will not
commit the 150% extent. Before follow-up 1 it ended in the 2 s timeout and an adoption; with follow-up 1 it ends in the
timeout and N3's 2 s bound. Either way the right 100% layout lands about 4 s after the change instead of about 0.3 s.


**The frame's scale (review).** The scale compared is the one the frame was last told, not `view->output`'s: wlroots
0.18's scene sends a surface the scale of its scene buffer's primary output (the largest overlap), and labwc chooses
`view->output` its own way, so the two can differ for a window across two outputs; comparing with `view->output` would
refuse every (correct) layout there and leave each to S2. wexcomp computes the frame's scale as wlroots picks a
buffer's primary output, for the whole frame: the scale of the output the frame overlaps most (`frame_scale`), the last
one kept while there is none (minimized, hidden: wlroots then sends nothing and the surface keeps its last scale, B4).
Not a record of the scene's notifications (found in testing): while hosted, the frame's surface is shown by four ring
buffers, each told the scale of its own primary output, and a maximized frame whose right piece reached a few pixels
into the 150% output had a recorded scale flapping between 120 and 180; a group created at the wrong one ignored the
native's answer as a scale change in progress. Note that Wine's own scale comes from its monitor data, not from any
preferred scale, so the frame's scale here is the compositor's view of where the frame is. Every comparison is in 120ths (`round(scale * 120)`), never between floats (B3). The margin ratio in `wex_scene_reconfigure`
uses the same frame scale (review nit). C5: `scene->scale` is one thing on every path, the scale of the layout the group
is laid out for: the request's scale (`configure_foreign_frame`), or the frame's told scale for a request without one;
`reconfigure_commit`, N2, the timeout, the kept paths and `wex_scene_create` all record it so.

**Change, not mismatch (review R1).** With `scene->scale` being Wine's scale (C5) and the frame's scale being the
compositor's (largest overlap), the two can differ for as long as a window stays across two outputs. Comparing them
refused every layout there and held the commit branches' "scale change in progress" forever. So the frame's scale is
recorded with every `scene->scale` (`laid_told120`, `scene_lay_scale`: create, `reconfigure_commit`, N2, the timeout,
the kept paths and the same-box path), and what counts is a change of the frame's scale since then
(`frame_scale_changed`): S1 refuses a layout for `scene->scale` only after that change, and the commit branches hold
only while it lasts. A persistent mismatch costs at most one S2 run per crossing; a real scale change behaves as before.

**A change no layout follows (review S3).** A window dragged across outputs changes its frame's scale while Wine's
scale and mapped box stay, so Wine sends nothing and nothing is refused: the change would hold the commit branches
until something changed the box (as before BINT-4 with `view->output`). When a commit branch first finds the change
with no transaction and no refused layout pending, a 4 s timer starts (`change_timer`), disarmed by `scene_lay_scale`;
if it fires (no transaction, no refused layout) the group keeps Wine's scale, takes the frame's current one, and the
ring is applied again ("no layout followed the frame's scale change in 4 s"). A crossing costs at most 4 s of frozen
ring. A stale same-box layout no longer discards a refused one (it says nothing new; S2 still runs the newer one).
Known limit (accepted in review): a frame's scale can change with no frame commit (an output added, removed or moved
under a static frame); then nothing arms the bound until the frame's next commit, and only that commit can be held, at
most 4 s.

**Never a maximized state change (found in testing).** S1 refuses only while the frame's maximized state is the one the
group was laid out for: a refused restore held for S2 let the maximized-state cap (2 s) take the native's size with the
wrong state first, and the restore came back at the maximized size. BINT-4's stale layouts come with the state
unchanged, so its case (a maximized box made at the old scale) is still refused. The trade: a change of state and scale
together is not refused and takes follow-up 1's path (the transaction, then N2/N3 if its frame is late), bounded, as
before BINT-4.

**The same box (review R2).** B5 makes Wine send the group's own box with the new scale after a conversion that leaves
the mapped rectangle unchanged; it ends the scale change in progress (`scene->scale` and `laid_told120` recorded) like
any layout. A same-box layout that is S1's pair records nothing (no old-scale extent into the margins).

**Rule S1.** A `configure_foreign_frame` whose scale is the scale the group was laid out at (`scene->scale`) while the
frame's scale has changed since is a layout for a scale the output has left. It is not run: no transaction, no
`commit_foreign_internal`, and the reply is `configured_foreign(serial, ACTIVE)` (the group exists, at its previous
layout; ACTIVE for the reason of follow-up 1's (a)). Only that pair is refused: a request whose scale is neither the
group's nor the frame's is run as today, so a disagreement about which output a frame is on cannot stall its layouts. A
request without a scale (`configure_foreign`) is run as today.

**Bound S2.** A refused layout is kept (box, extent, serial, scale), the newest replacing an older one. If no transaction
begins within 4 s of the first refusal, the newest refused one is run then, logged (a Wine that never processes the new
scale gets today's behaviour, not a frozen group). 4 s, not 2 (found in testing): Wine's scale comes from its monitor
data, not from the preferred scale the frame is told, and its driver waits up to 2 s for the shell's conversion, so Wine
can take over 3 s to send its first layout for the new scale (about 3.4 s after a maximized scale change in the lab);
a 2 s bound fired before it and ran the stale layout. The bound is for a Wine that never catches up, not one on its way.
The 4 s run from the first refusal and are not restarted by later refusals, so a stream of them (a drag under a persistent mismatch) cannot hold the layout off. B1: any transaction, a
layout and an interactive resize alike, discards the refused layout (`resize_begin`, as follow-up 1's waits), and S2's
timer returns while a transaction runs; a request for the box the group already has discards it too; a drop, an
uncommit and the group's end free it with the scene (the timer is removed in `wex_scene_destroy`).

B2, the reply of a layout S2 runs: none. Wine got ACTIVE for that serial when it was refused, and its reply handler acts
on a reply only for its newest serial and then only reruns `wayland_wex_update_hosting`; a second reply could at most
repeat that, but sending none keeps one reply per request. The transaction S2 starts is marked so that `resize_finish`
sends no `configured_foreign` for it. The hook case below checks there is exactly one reply line per serial.

B5, the driver: `wayland_wex_update_hosting` also sends a layout when the window's scale differs from the scale of the
last one sent (`wex_host_scale`), not only when the mapped rectangle or the content size changed. Without it, a scale
conversion that leaves the mapped rectangle unchanged sent nothing after a refusal and only S2 ran the refused (then
correct) box, 2 s late. With it a refusal is always followed by Wine's fresh layout once Wine has the new scale, and S2
stays a safety bound. One condition in `wayland_wex.c`; with an older compositor (no refusals) it sends one more layout
per scale change, which matches the box the group has and changes nothing.

**Test.** BINT-4 shows only in some orderings. Delaying the frame's scale notification cannot force it: wexcomp links
the system wlroots 0.18, whose scene sends a surface its preferred scale by itself when the surface's outputs update,
next to wexcomp's own call; a hook would have to patch both. Instead:

- The natural rate. In follow-up 1's runs the case appears in the maximized scale steps (a 150% maximized layout
  853x496 arriving at 100%, the frame at 1288x778 for an announced 859x519, then a 2 s timeout). The baselines (both
  modes, several runs) count "layout transaction timed out" lines and "refused" lines before and after the fix; after
  it the old-scale layouts are refused and those timeouts are gone.
- The rule, forced. `WEX_TEST_STALE_LAYOUT=1` replays the group's previous layout request (its box, its extent and its
  scale in 120ths; a test serial Wine ignores, since its reply handler checks the serial) once, on the frame's first
  commit after an output scale change. S1 must refuse it (logged), start no transaction, and Wine's own next layout must
  discard it ("discarded by a new transaction", B1); the case must pass in both modes.
- S2, forced. `WEX_TEST_STALE_LAYOUT=2` also holds Wine's next layout request for 6 s once the replay was refused
  (queued, then processed, so Wine's serial flow is intact; holding an unrelated request, a restore's, broke the case
  in testing): S2 must run the refused layout at 4 s, logged, with no second reply for its serial (B2), and the case
  must still settle (Wine's held layout follows at 6 s).
- The replay is the last layout 1 px narrower: the last layout's own box is the group's, and a request for it runs
  nothing (no refusal is needed), while a stale layout has another box.
- Across two outputs (HEADLESS-1 at 100%, HEADLESS-2 at 150%): the dpimove and dragback baselines move a hosted frame
  across the boundary; no layout may be refused there while Wine's scale matches the frame's told scale.

- A persistent mismatch (review R1): `WEX_TEST_FRAME_SCALE=<120ths>` makes every hosted frame's scale that value
  (`wayland-group-drop-cases.sh FRAMESCALE=180`, the maximized case on the 100% output, both modes): at most one layout
  run by S2, none refused after it, the case passes.
- A change no layout follows (review S3): `WEX_TEST_FRAME_SCALE_LATE=<120ths>` switches the frame's scale after the
  k-th completed layout (`WEX_TEST_FRAME_SCALE_LATE_AT`) and arms the change's bound as a dragged frame's commit would
  (`FRAMESCALE_LATE=180 LATE_AT='1 2 3 4'`, both modes): each switch must end within about 5 s, by the bound or by a
  layout that came first, with no drop and the case passing, and the bound itself must fire in at least one run.
- The same box (review R2): with the compositor at debug level, "Hosted group kept across a scale change" stops once
  Wine's layout for the new scale lands, a same-box one included.

The follow-up 1 suite and the baselines must still pass.

## D6 follow-up 3: a size the native client snaps to is followed, not adopted as the intent (the RESNAP rule) (2026-12-08; review: GO for R1 and R2; second review: G1, N1, N2, (b), (a'), the restore's drift)

On follow-ups 1 and 2. The shell (`src/dlls/wexshell/linux_windows.c`) and, from the second review, wexcomp
(`wex-scene.c`: (b) and (a') below); no Wine change.

**What happens.** A native client that snaps its size (a terminal fitting whole cells; `scripts/wayland-resnap-client.c`
rounding to 7 px) answers a requested client box with a slightly smaller one, and can change its size by itself
(`RESNAP=1`). Two symptoms, measured 2026-12-08 on wexcomp d087afee:

1. With `waylanddpi`, the shell adopts the snap as the window's intent. A client-made change (geometry tagged serial 0)
   is followed by `observe_wayland_window` with a plain `SetWindowPos`, so `configure_host` records the snapped size as
   `lw->intended`, and the next `WM_DPICHANGED` converts from it: `RESNAP=1 wayland-scale-cycle.sh` with `waylanddpi`
   ends 403 px wide at 150% (want 360) and 270 at 100% (want 240), 5 of 9 checks failing. With the switch off it
   passes 9 of 9 (`scale_window_inner` keeps `__wex_dip_client` and takes a change within one snap as a snap, BINT-2).
2. With the switch off, a snapped answer costs two 2 s layout timeouts (max-off 4, move-off 2 per run). Wine asks
   240x169, foot answers 240x165; the frame has to follow, but its size is the shell's to set, and the shell's untagged
   path ignores the native's geometry while its own request is pending (`geometry_pending`, 2 s), so the transaction
   times out. Wine then sends its intended box again; foot acknowledges but commits nothing, and that transaction
   times out as well.

**One tolerance, one helper (review).** `wex_within_snap(want, got, percent)`: 15% or 24 px per axis, both axes at
once (a terminal snaps both; a change beyond one snap on either axis is a resize, columns added, and becomes the whole
intent). Used by `scale_window_inner` (15), `scale_answer` (20: the answer to a scale conversion carries the
conversion's own rounding as well as the snap, B213), R1 and R2 (15).

**One writer for the intent (review).** `lw->intended` (96-DPI units at the window's DPI, `WM_DPICHANGED` with the
switch on) and the `__wex_dip_client` property (120ths of the window's scale, `scale_window_inner`) hold the same
thing with different update rules. `set_intended()` writes both, converting with the window's scale
(`window_scale120`: its DPI with the switch on; without it `GetDpiForWindow` stays 96 at every output scale, so the
scale its placement was last converted to, or the shell's applied scale). Every write goes through it: the first
placement (`map_place`), `configure_host` for a size that is not internal, the user's resize (`WM_EXITSIZEMOVE`; it
converted with `lw->dpi`, 96 without the switch, so at 150% it stored pixels as device-independent units) and the
first `WM_DPICHANGED`. A host's own scale conversion (`scale_window_inner`) is internal, or every conversion would round
the intent again. Merging the two stores into one is a later cleanup, not this item.

**R1, the intent.** In `observe_wayland_window`'s follow path (a client-made change, or an untagged observation the
shell follows), a client size within one snap of the intent (both axes, `intended_pixels`) is followed with
`sizing_internal` set: the frame takes the size, the intent stays. A larger change is a resize and becomes the intent.
Only there: a program's `SetWindowPos` or a size change by `wex-winctl` of a few pixels stays a real intent.

**R2, the untagged answer.** While the shell's own request is pending (switch off), an observation answers it when it
is at the requested top left (2 px), within one snap of the requested size, not the observation from when the request
was made (`observed_at_request`, recorded in `configure_host`), and, per axis, no farther from the request than that
one was (`snap_answer`). The frame then follows it at once. Untagged geometry cannot say what it answers: the native's
previous size, queued before the request, can be within one snap of a small request, and taking it would snap the frame
back (B231's shape on the off path); the guard refuses it. A geometry further away waits for the 2 s bound as before.

**R3, deferred (review), replaced by (b) and (a') (second review, 2026-12-08).** Measured with R1/R2: the switch-off
timeouts remained on a restore from maximized (max-off 6). Traced: the restore's layout (T1) starts while the frame's
pending position is still the maximized one, and the shell's move arrives during it; `wex_scene_view_moved` only held
the scene then, so the native's answered size was reported at the old place, R2's top-left test refused it (rightly),
and the shell could follow only after T1's timeout; Wine's next layouts then asked for sizes the native already had and
waited for commits that never came. Two compositor rules (wexcomp `wex-scene.c`):

- **(b), a native already at the size.** A layout that asks the native for the size it already has, with no configure
  outstanding (none sent and unacknowledged, none scheduled), is ready at once: no xdg configure is sent, and the
  transaction waits for the frame only (and completes at once when the frame is at its size too). A native that still
  owes an answer to an earlier configure is not at its answer.
- **(a'), the native's place moves with the frame.** A frame that moves while an automatic transaction runs moves the
  native's logical place (current, pending, the transaction's requested and actual) to the frame's pending position plus
  the layout's client offset, assigned directly (as `wex_scene_destroy` does) so the held scene nodes stay. Its answer
  is then reported where the frame puts it, and R2 follows it within the transaction. Interactive transactions keep
  theirs; after the answer, the move sends one update. Computing another place only in the report was refused in review:
  the native would have two positions.

**Second review, shell.** G1: `snap_answer` also refuses the old size at a new place (a frame moved before the native
answered reports the native moved with its old size), unless that size is the request's; a native that snaps back to
its old size waits for the bound. N1: internal `SetWindowPos` calls save and restore `sizing_internal`. N2: one helper,
`host_window`, for a host's `linux_window`. Finding 2, the restore drifted the intent by a cell per round (foot 169 ->
165 -> 156): the restore rectangle holds the followed snap, or the driver's ratio conversion of it on a scale change while
maximized (`wayland_scale_restore_rect`), and `configure_host` took the restore's size as a new intent. Now a restore
from maximized asks for the intended client size when its rectangle is within one snap of it (`WM_WINDOWPOSCHANGING`,
`restore_to_intent`), and the first size after leaving maximized within one snap is not a new intent (`lw->zoomed`).

**Measured (lab, 2026-12-08, foot).** Every case passes in both modes. Layout timeouts with the switch off: max 6 -> 3
(shell fixes) -> 2 ((b)) -> 0 ((a')); grow 0; resnap 0; move 2. The move pair is not RESNAP's: wexhost's `map_event` maps
untagged native geometry by multiplying absolute logical coordinates by the scale, right only for an output at the
origin; on a 150% output at x=1280 foot is reported 640 px to the right (1984 instead of 1344), R2 refuses it, and after
the 10 s scale hold the frame follows it to the wrong place (the move case checks the second output "anywhere"). Its own
item.

**Tests.**

- `RESNAP=1 wayland-scale-cycle.sh` in both modes: 9 of 9 each.
- The natural rate of layout timeouts in the max and move baselines: 0 with the switch off (today 4 and 2), 0 with it on.
- R2's guard (negative): with the switch off, `wex-winctl` grows a hosted foot window by about 10-20 px; the frame ends
  at the request or foot's answer to it, never at the old size.
- R1 (positive intent): with the switch on, a `wex-winctl` resize beyond the tolerance becomes the intent; the next
  scale conversion keeps it.
- `SNAP=7` drop cases in both modes, and the full D6 suite.

## B263 design (draft, for review before code)

`map_event` multiplies absolute logical coordinates by the scale. Right only for the output at the origin; on a second
output the right mapping is `win32_origin(output) + (x - logical_origin(output)) * scale`, which is what the driver's
`wayland_output_layout_map` does (`display.c`; arrangement by `output_info_array_arrange_physical_coords`, Wine's own
overlap-resolving rule). The shell cannot call that: it is unix-side, in the driver, and its only caller today is
`wayland_zones.c`.

Options for giving `map_event` the output origins:

- (P) The driver publishes the layout. It already owns the Win32 arrangement and publishes `__wine_wayland_scale_120`.
  Needs a way to carry a small table to the PE side (properties carry one pointer-sized value; not a table).
- (Q) wexhost's unix side already connects to the compositor (`wloutput.c`: heads with logical x/y, scale, mode). Move
  the arrangement helper into a header both use (`wine/include/wexwayland.h`, a STOCK_CHANGES entry), cache the table
  there, refresh on output-manager events, and add one unix call `layout_map(point, scale)` that `map_event` uses.
  The output is the one nearest the rect's top-left, as the driver does. No protocol change.
- (R) Compositor sends the output's logical origin (new wex-window event, since 19) and the PE side matches a Win32
  monitor by physical size and scale. Ambiguous for identical outputs. Not recommended.

Recommendation: (Q). One helper, one rule, no protocol change; the cost is the shared header and a cached table.
Tests: CASE=move OUTPUTS=2 checks the position on HEADLESS-2 within 2 px of the request and counts zero layout
timeouts; the single-output and per-monitor-DPI paths stay byte-identical (the table has one output at the origin).

### As built (reviewer's variant of P, 2026-12-08)

The Session 0 reviewer's design review changed the route: Q shared the code but not the state (a second connection and a
different protocol would arrange the outputs differently on a fractional scale or during hotplug). Built instead:

- `wex_wayland_output_origins` in winewayland.so (default visibility; the prototype's type and the symbol name are in
  `wexwayland.h`, no new file): the output nearest a logical point, as its logical origin, its Win32 origin (relative to
  the primary); the scale stays the event's. `wayland_output_layout_map` shares its output collection and nearest-output search.
- wexhost's unix side finds the loaded `winewayland.so` with `dl_iterate_phdr` (its place differs between a build tree and
  an install) and calls the symbol, one unix call (`wm_output_origins`); a miss is retried at most once a second, only a hit is cached. No driver (X11): `ERROR_NOT_SUPPORTED`, and
  `map_event` takes the coordinates from the origin as before.
- D2: the output is picked once per rectangle, from its top left. D1: the whole of `map_event`, the frame-local
  reconciliation included, runs on output-local coordinates (event minus the output's logical origin); the output's Win32
  origin is added at the end. A stored event re-run on a DPI change (A2) maps against the layout as it is then.
- Tests (`wayland-placement-cases.sh CASE=move`): the position on HEADLESS-2 within `PTOL` (3) px of the request, no layout
  timeout from the moves, `OUT2POS=-1280,0` (the second output left of the origin), `MOVEOFF=61`/`67` (odd logical
  positions at 150%, where the reconciliation fires) and `STRADDLE=100` / `-100` (a frame across both outputs).
  Before the fix `move-off` had the foot at output-x 705 (wanted 64) and two layout timeouts; `move-left` had foot right
  by the left layout; a straddle takes two timeouts with or without the fix (the compositor's scale flip, not B263).
