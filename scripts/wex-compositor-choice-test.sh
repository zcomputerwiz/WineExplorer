#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Runs the compositor choice block of wine-explorer-wayland-session.sh for real (headless backend) and prints which
# binary came up: the re-runnable check of the wexcomp / wexcomp-fx choice and of the fallback (docs/WAYLAND_BLUR.md).
#
#   wex-compositor-choice-test.sh SESSION_SCRIPT PLAIN_BIN FX_BIN
#
# The environment is the session's: WEX_BLUR (unset or 0: wexcomp; 1 or auto: wexcomp-fx), WEX_RENDER_NODE_GLOB (a
# glob of nodes, default /dev/dri/renderD*; a glob that matches nothing is "no render node"). To test the fallback, pass
# an FX_BIN that exits at once (a stub script): the last line then names wexcomp. The last line is
# "RESULT started /path/to/the/binary" or "RESULT compositor_failed". Needs a wexcomp that runs headless; in a WSL
# distribution run it where /tmp/.X11-unix is writable (unshare -m, tmpfs over /tmp/.X11-unix).
set -u
S=${1:?usage: wex-compositor-choice-test.sh SESSION_SCRIPT PLAIN_BIN FX_BIN}
compositor_bin=${2:?}
export WEX_WEXCOMP_FX_BIN=${3:?}
XDG_RUNTIME_DIR=$(mktemp -d)
export XDG_RUNTIME_DIR
chmod 700 "$XDG_RUNTIME_DIR"
state=$(mktemp -d)
compositor_config=$XDG_RUNTIME_DIR/cfg
mkdir -p "$compositor_config"
echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' > "$compositor_config/rc.xml"
shell_socket=wex-shell-0
export WEX_SHELL_SOCKET=$shell_socket WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1
unset DISPLAY WAYLAND_DISPLAY
compositor=
compositor_failed() { echo "RESULT compositor_failed"; kill "$compositor" 2>/dev/null; exit 3; }
# the block from its comment to the first line that is only "fi" (the session script's choice, as it runs there)
eval "$(sed -n '/^# wexcomp-fx is the SceneFX build/,/^fi$/p' "$S")"
echo "RESULT started $(readlink "/proc/$compositor/exe" 2>/dev/null)"
kill "$compositor" 2>/dev/null
wait "$compositor" 2>/dev/null
rm -rf "$XDG_RUNTIME_DIR" "$state"
