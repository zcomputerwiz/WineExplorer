<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Startup timing harness (Notepad, DComp)

Measures how long after Notepad's tab strip its editor text appears, and where the time goes. Written for the U1
guest (packaged Notepad installed with `wasdk-run.sh`, `applaunch.exe` in `$LAB/claude`, Xvfb on `:99`); adapt `LAB`,
`CAND` and the crops for another lab. Used for `docs/DCOMP_SURFACE_FRAMES.md`.

| Script | What |
| --- | --- |
| `np-timing.sh TAG` | One launch, back-to-back `xwd` grabs (11-15 ms apart): launch-to-frame, launch-to-text, the gap, uptimes, load average |
| `np-cpu.sh TAG` | The same, untraced, with per-thread CPU from `/proc` per 50 ms bucket around frame and text |
| `np-stalls.sh TAG FROM TO` | WineD3D CS stalls per thread in a `+d3d_perf` run between two uptimes |

Rules (Orchestrator, 2026-12-09): timed runs take `/mnt/wsl/wex-timing.lock` exclusive on the WSL side
(`flock -o -x /mnt/wsl/wex-timing.lock ssh ... bash np-timing.sh TAG`), because every WSL distro shares the kernel and
its CPUs; record the load average with each number and rerun when it is over 2; 10 launches per before/after figure.
The load `np-timing.sh` prints is the guest's own: a QEMU guest does not see a wexbuild batch loading the WSL VM. Read
the WSL VM's load on the WSL side (`cat /proc/loadavg` in any distro) and wait until it is low before each launch. On
2026-12-09 a batch at load 5-6 doubled the grab interval (12-15 ms to 20-50 ms) and the gap with it.

Reading the results:
- Traced runs (`NPD=...`) are slower; use them to locate stages, untraced runs for numbers. Wine's `+timestamp` equals
  the guest's uptime, so a log can be cut at the frame and text uptimes the timing line prints.
- `+d3d_perf` shows every `wined3d_cs_mt_finish` stall; one after "Unmapping resource ... through the CS" is a
  `Map(READ)` readback (DComp's `dcomp_surface_frame` before B+A).
- `+sync` is mostly lock wake-up noise; `+server` lines have no timestamps.
- About 1 launch in 50 ends in BNPAD-14 (CoreMessagingXP fail-fast): check `grep -c RaiseFailFast np.log` and rerun.
