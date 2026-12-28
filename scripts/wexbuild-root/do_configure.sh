#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
set -euo pipefail
START=$(date +%s)
echo "=== Configure starting at $(date) ==="
bash /root/WineExplorer/installer/configure-wine.sh
END=$(date +%s)
DURATION=$(( END - START ))
echo "=== Configure completed in ${DURATION}s (${DURATION} seconds) ==="
