#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-frame-rounding.sh: BINT-7, the hosted client box against the hosted frame at fractional scales. The driver
# (winewayland.drv) maps the frame (the window rectangle, wayland_surface_reconfigure) and the client box inside it
# (wayland_wex.c) to surface coordinates. Each edge is rounded on its own, so a box with no margin on a side, mapped from
# window-relative coordinates, could be 1 px larger than the frame: 853 against 852 at 150% (left 1000, width 1279), 640
# against 639 at 200% (left 1001); wexcomp's layout transaction then never completes (2 s timeout).
#
# No compositor is needed: the check compiles the driver's OWN functions, cut out of the source by name (map_rect_to_surface
# in wayland_surface.c, map_client_rect_to_frame in wayland_wex.c), against a stub surface, and sweeps window positions,
# widths and margins at the scales the lab and the shell use (1.25, 1.5, 1.75, 2, 2.5, 3, and the odd ones). For every
# client box (margins 0..40 on each side, including 0) the mapped box must lie inside the mapped frame, and a box with no
# margin must equal the frame. Run with the Wine tree as the argument (default: ../wine from the repository root).
# Also run with REGRESS=1 to apply the pre-fix mapping (the window-relative rectangle mapped on its own) and see it fail
# at 853/852 and 640/639: that is the proof the sweep catches the bug.
#
# Usage: scripts/wexbuild-root/wayland-frame-rounding.sh [wine-tree]
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WINE=${1:-$ROOT/wine}
DRV=$WINE/dlls/winewayland.drv
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

# the two functions, cut out by name: from their signature to the closing brace at column 0
cut_fn() { awk -v sig="$2" 'index($0, sig) == 1 { on = 1 } on { print } on && /^}/ { exit }' "$1"; }
cut_fn "$DRV/wayland_surface.c" "RECT map_rect_to_surface(" > "$T/map.inc"
cut_fn "$DRV/wayland_wex.c" "static RECT map_client_rect_to_frame(" > "$T/client.inc"
for f in map client; do
    [ -s "$T/$f.inc" ] || { echo "FAIL could not find the $f function in $DRV"; exit 1; }
done

cat > "$T/test.c" <<'EOF'
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
typedef struct { int left, top, right, bottom; } RECT;
struct wayland_surface { struct { RECT rect; double scale; } window; };
static void OffsetRect(RECT *r, int dx, int dy) { r->left += dx; r->right += dx; r->top += dy; r->bottom += dy; }
#include "map.inc"
#ifdef REGRESS
/* the mapping before the fix: the window-relative rectangle rounded on its own */
static RECT map_client_rect_to_frame_old(struct wayland_surface *s, RECT r) { return map_rect_to_surface(s, r); }
#define MAP map_client_rect_to_frame_old
#else
#include "client.inc"
#define MAP map_client_rect_to_frame
#endif

int main(void)
{
    static const double scales[] = { 1.25, 1.5, 1.75, 2.0, 2.25, 2.5, 3.0 };
    static const int margins[] = { 0, 1, 3, 8, 23, 40 };
    int fails = 0, checks = 0, shown = 0;
    unsigned s, m;
    int left, width, top;

    for (s = 0; s < sizeof(scales) / sizeof(scales[0]); s++)
    for (left = 997; left <= 1010; left++)
    for (top = 100; top <= 103; top++)
    for (width = 1275; width <= 1283; width++)
    for (m = 0; m < sizeof(margins) / sizeof(margins[0]); m++)
    {
        int ml = margins[m], mr = margins[(m + 2) % 6], mt = margins[(m + 1) % 6], mb = margins[(m + 3) % 6];
        struct wayland_surface surf = { .window = { { left, top, left + width, top + 700 }, scales[s] } };
        RECT frame = map_rect_to_surface(&surf, surf.window.rect), box;
        RECT client = { ml, mt, width - mr, 700 - mb };
        int fw, fh;

        OffsetRect(&frame, -frame.left, -frame.top);   /* the frame in its own coordinates */
        fw = frame.right; fh = frame.bottom;
        box = MAP(&surf, client);
        checks++;
        if (box.left < 0 || box.top < 0 || box.right > fw || box.bottom > fh ||
            (ml == 0 && box.left != 0) || (mr == 0 && box.right != fw) ||
            (mt == 0 && box.top != 0) || (mb == 0 && box.bottom != fh))
        {
            fails++;
            if (shown++ < 6)
                printf("  scale %.2f window left %d width %d margins %d,%d,%d,%d: box %d..%d x %d..%d in a frame %d x %d\n",
                       scales[s], left, width, ml, mt, mr, mb, box.left, box.right, box.top, box.bottom, fw, fh);
        }
    }
    printf("%d of %d client boxes outside their frame or off an edge that has no margin\n", fails, checks);
    return fails != 0;
}
EOF

BUILD=(cc -O1 -I"$T" -o "$T/test" "$T/test.c" -lm)
[ -n "${REGRESS:-}" ] && BUILD=(cc -O1 -DREGRESS -I"$T" -o "$T/test" "$T/test.c" -lm)
"${BUILD[@]}" || { echo "FAIL the check did not compile"; exit 1; }
"$T/test"; RC=$?
if [ -n "${REGRESS:-}" ]; then
    [ $RC != 0 ] && echo "PASS the old mapping is caught (expected failures above)" || { echo "FAIL the old mapping passes: the sweep does not catch BINT-7"; exit 1; }
    exit 0
fi
[ $RC = 0 ] && echo "PASS frame rounding: every client box is inside its frame" || echo "FAIL frame rounding"
exit $RC
