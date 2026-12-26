#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Stage U2 with real starts (docs/UPDATES_DESIGN.md sections 5, 8, 9): see updates-u2.py, which has the cases and the options.
exec python3 "$(dirname "$0")/updates-u2.py" "$@"
