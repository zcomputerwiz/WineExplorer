#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# check-wex-protocol-xml.sh: wex-window-v1.xml exists in three places (the compositor, wexhost, Wine's Wayland driver) and
# is one protocol: the compositor's is canonical (COMPOSITOR_REVIEW H6). Fails if a copy differs (line ends aside) and
# names the interface versions of each. Run from the repository root with the submodules checked out.
cd "$(dirname "$0")/.." || exit 2
CANON=wexcomp/protocols/wex-window-v1.xml
COPIES="src/dlls/wexhost/wex-window-v1.xml wine/dlls/winewayland.drv/wex-window-v1.xml"
rc=0
versions() { grep -o '<interface name="[a-z_0-9]*" version="[0-9]*"' "$1" | sed 's/<interface name="//; s/" version="/=/; s/"//' | tr '\n' ' '; }
[ -f "$CANON" ] || { echo "FAIL $CANON is missing (wexcomp submodule not checked out?)"; exit 2; }
for f in $COPIES; do
    [ -f "$f" ] || { echo "FAIL $f is missing"; rc=1; continue; }
    if diff -q <(tr -d '\r' < "$CANON") <(tr -d '\r' < "$f") > /dev/null; then
        echo "PASS $f is the canonical protocol"
    else
        echo "FAIL $f differs from $CANON"; echo "  canonical: $(versions "$CANON")"; echo "  $f: $(versions "$f")"; rc=1
    fi
done
exit $rc
