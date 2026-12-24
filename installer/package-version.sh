#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Shared version computation for wineexplorer, wineexplorer-session, and wexcomp.
# All three share Source: wineexplorer and the same version so phasing and exact
# dependencies move them together as one release.

WEX_SOURCE_PACKAGE="wineexplorer"
WEX_VERSION_BASE="11.19"
WEX_VERSION_FALLBACK="11.19-wineexplorer1"

# Compute WEX_PACKAGE_VERSION for the WineExplorer checkout at ROOT_DIR.
# WEX_PACKAGE_VERSION_SUFFIX (e.g. wex20261222081200.2478c3d1ced0 or ...dirty)
# lets callers that package a git archive export (build-test-iso.sh) or run
# package-wexcomp.sh apart from package-wine.sh pass one explicit version suffix.
#
# Every computed version sorts above every earlier fixed and per-package version:
#   11.19+wex... > 11.19-wineexplorer2 > 11.19-wineexplorer1 > 1.0+wex... > 1.0-1 > 0.8.3+wex... > 0.8.3+git...
wex_compute_package_version()
{
    local root_dir="${1:?root_dir required}"
    local suffix="${WEX_PACKAGE_VERSION_SUFFIX:-}"
    local revision commit_time dirty diff_rc

    if [ -n "$suffix" ]; then
        if [[ ! "$suffix" =~ ^[A-Za-z0-9][A-Za-z0-9.+~]*$ ]]; then
            echo "ERROR: Invalid WEX_PACKAGE_VERSION_SUFFIX: $suffix" >&2
            exit 1
        fi
        WEX_PACKAGE_VERSION="${WEX_VERSION_BASE}+${suffix}-1"
        return 0
    fi

    if command -v git >/dev/null 2>&1 && [ -e "$root_dir/.git" ] &&
       revision=$(git -c safe.directory='*' -C "$root_dir" rev-parse HEAD 2>/dev/null) &&
       [[ "$revision" =~ ^[0-9a-f]{40}$ ]] &&
       commit_time=$(TZ=UTC git -c safe.directory='*' -C "$root_dir" log -1 --format=%cd --date=format-local:%Y%m%d%H%M%S HEAD 2>/dev/null) &&
       [[ "$commit_time" =~ ^[0-9]{14}$ ]]; then
        dirty=""
        diff_rc=0
        # Ignore dirty submodule worktrees because scripts/assemble.sh modifies wine/ during a normal build;
        # a moved submodule commit (gitlink mismatch) or any changed tracked file in this repo still adds .dirty.
        git -c safe.directory='*' -C "$root_dir" diff --ignore-submodules=dirty --quiet HEAD -- 2>/dev/null || diff_rc=$?
        if [ "$diff_rc" -ne 0 ]; then
            dirty=".dirty"
        fi
        suffix="wex${commit_time}.${revision:0:12}${dirty}"
        WEX_PACKAGE_VERSION="${WEX_VERSION_BASE}+${suffix}-1"
    else
        echo "WARNING: No git checkout found at $root_dir (or git unavailable); using fixed fallback package versions." >&2
        WEX_PACKAGE_VERSION="$WEX_VERSION_FALLBACK"
    fi
}
