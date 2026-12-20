#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
cd /home/debian/uwp-u1-20261111/build/candidates/m1238
uptime; df -h / /home/debian/uwp-u1-20261111/build | tail -2
for r in tbr310 tbr312; do echo "== $r"; ls parity-$r 2>&1 | head; cat parity-$r/phase parity-$r/summary 2>&1 | tail -8; tail -5 parity-$r/log 2>&1; done
ls -la /home/debian/uwp-u1-20261111/claude/iprobe-x64.tar /home/debian/uwp-u1-20261111/claude/xamlshim-itsel-win-x64.zip
pgrep -a Xvfb; pgrep -a lab-wm; pgrep -c wineserver
true
