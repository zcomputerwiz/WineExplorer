#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wine-source-date.sh BUILD_DIR: the time of the Wine commit that BUILD_DIR is built from, in seconds, for SOURCE_DATE_EPOCH: the
# linkers then write that into the DLLs and programs, not the time of the build (OS-154). For every make in a Wine build
# (scripts/lab/wex-make.sh, installer/package-wine.sh). Prints nothing, with status 1, when there is no such commit.
cd "${1:?usage: wine-source-date.sh BUILD_DIR}" 2>/dev/null || exit 1
srcdir=$(sed -n '/^srcdir *= */{s///p;q}' Makefile 2>/dev/null)
[ -n "$srcdir" ] && [ -e "$srcdir/.git" ] || exit 1
exec git -c safe.directory='*' -C "$srcdir" log -1 --format=%ct HEAD 2>/dev/null
