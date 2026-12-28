#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Manual prefix migration script: converts an existing full standalone Wine prefix (~1.7 GB)
# into a lightweight split prefix (< 10 MB) referencing the shared machine root
# (/var/lib/wineexplorer/machine).
#
# NOTE: This script does NOT run automatically. It must be invoked explicitly by
# an administrator or user wishing to migrate an existing monolithic prefix.
#
# Usage:
#   migrate-prefix-split.sh [PREFIX_PATH]
#
# If PREFIX_PATH is omitted, $WINEPREFIX or $HOME/.wine is used.
set -euo pipefail

# the shared library (scripts/lib/wex-common.sh): installed, else next to this script in the repository
# (an installed copy older than this script lacks wex_machine_links: the repository's is taken then)
for wex_lib in "${WEX_LIB_DIR:-/usr/local/lib/wineexplorer}/wex-common.sh" "$(dirname -- "$(readlink -f -- "$0")")/lib/wex-common.sh"; do
    [ -r "$wex_lib" ] && . "$wex_lib" && declare -F wex_machine_links >/dev/null && break
done
declare -F wex_machine_links >/dev/null || { echo "Error: no wex-common.sh with wex_machine_links (WEX_LIB_DIR)" >&2; exit 1; }

MACHINE_ROOT="${WEX_MACHINE_ROOT:-$(wex_machine_root)}"
TARGET_PFX="${1:-${WINEPREFIX:-$HOME/.wine}}"
TARGET_PFX="$(realpath "$TARGET_PFX" 2>/dev/null || echo "$TARGET_PFX")"

echo "=== WineExplorer Prefix Split Migration ==="
echo "Target prefix: $TARGET_PFX"
echo "Machine root:  $MACHINE_ROOT"

# Precondition checks
if [ ! -d "$TARGET_PFX" ] || [ ! -d "$TARGET_PFX/drive_c" ]; then
    echo "ERROR: Target prefix $TARGET_PFX does not exist or is not a valid Wine prefix." >&2
    exit 1
fi

if [ ! -d "$MACHINE_ROOT/drive_c/windows/system32" ]; then
    echo "ERROR: Shared machine root at $MACHINE_ROOT does not exist or is incomplete." >&2
    echo "Please run /usr/local/bin/wex-setup-machine.sh as root first." >&2
    exit 1
fi

# Check if already migrated
if [ -L "$TARGET_PFX/drive_c/windows" ]; then
    CURRENT_LINK="$(readlink "$TARGET_PFX/drive_c/windows" || true)"
    echo "Target prefix is already a split prefix (drive_c/windows -> $CURRENT_LINK)."
    exit 0
fi

# Ensure wineserver is not running for this prefix
if command -v wineserver >/dev/null 2>&1; then
    WINEPREFIX="$TARGET_PFX" wex_end_wineserver wineserver || { echo "Error: Wine still runs for $TARGET_PFX; nothing was changed." >&2; exit 1; }
fi

# Measure original size
ORIG_SIZE_MB=$(du -sm "$TARGET_PFX" 2>/dev/null | awk '{print $1}' || echo "unknown")
echo "Original prefix size: ${ORIG_SIZE_MB} MB"

# Create a safety backup of user registry and private profile before modification
TIMESTAMP="$(date +%Y%m%d_%H%M%S)"
BACKUP_DIR="${TARGET_PFX}.pre-split-backup-${TIMESTAMP}"
echo "Backing up user registry and configuration to $BACKUP_DIR..."
mkdir -p "$BACKUP_DIR"
[ -f "$TARGET_PFX/user.reg" ] && cp -a "$TARGET_PFX/user.reg" "$BACKUP_DIR/"
[ -f "$TARGET_PFX/system.reg" ] && cp -a "$TARGET_PFX/system.reg" "$BACKUP_DIR/"
[ -f "$TARGET_PFX/userdef.reg" ] && cp -a "$TARGET_PFX/userdef.reg" "$BACKUP_DIR/"
if [ -d "$TARGET_PFX/drive_c/users" ]; then
    mkdir -p "$BACKUP_DIR/users"
    for user_dir in "$TARGET_PFX/drive_c/users/"*; do
        [ -d "$user_dir" ] || continue
        base_name="$(basename "$user_dir")"
        [ "$base_name" = "Public" ] && continue
        cp -a "$user_dir" "$BACKUP_DIR/users/" 2>/dev/null || true
    done
fi

# Move (never delete) the old machine folders into the backup, then link the machine root's.  Programs the user
# installed into this prefix live there; they stay in the backup until the user reinstalls them or an administrator
# copies them into the machine root (C:\Program Files) and imports their keys from the backed-up system.reg.
echo "Moving the old machine folders to $BACKUP_DIR and linking the shared ones..."
mkdir -p "$BACKUP_DIR/drive_c/users"
MACHINE_LINKS="$(wex_machine_links)"   # a failure stops the migration here (set -e), not silently in the loop
# the machine links of a split prefix (wex_machine_links): a folder is moved to the backup first (the hives were
# copied there above); a part the machine root lacks is left as it is
while IFS= read -r rel; do
    [ -e "$MACHINE_ROOT/$rel" ] || continue
    case "$rel" in
        drive_c/*)
            if [ -e "$TARGET_PFX/$rel" ] && [ ! -L "$TARGET_PFX/$rel" ]; then
                mv "$TARGET_PFX/$rel" "$BACKUP_DIR/$rel"
            fi ;;
    esac
    ln -sfn "$MACHINE_ROOT/$rel" "$TARGET_PFX/$rel"
done <<< "$MACHINE_LINKS"

# Synchronize .update-timestamp
if [ -f "$MACHINE_ROOT/.update-timestamp" ]; then
    cp -a "$MACHINE_ROOT/.update-timestamp" "$TARGET_PFX/.update-timestamp"
fi

# Measure new prefix size
NEW_SIZE_MB=$(du -sm "$TARGET_PFX" 2>/dev/null | awk '{print $1}' || echo "unknown")
echo "Migration complete."
echo "Prefix size reduced from ${ORIG_SIZE_MB} MB to ${NEW_SIZE_MB} MB."
echo "Backup preserved at: $BACKUP_DIR"
