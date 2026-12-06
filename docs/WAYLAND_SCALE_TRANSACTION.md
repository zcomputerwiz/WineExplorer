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
