# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
param([string]$Script, [string]$Args1 = '')
# push a local script from D:\WSL\g4b2-xfer to the U1 guest's claude/ folder and run it (55 s limit). The push goes
# through u1push.ps1, which stops the caller when it is refused or fails, so the guest never runs an older copy.
& "$PSScriptRoot\u1push.ps1" $Script $Script | Out-Host
$lab = '/mnt/d/DeepThought/Projects/WineExplorer/scripts/lab/uwp/owned-lab.py'
$dst = "/home/debian/uwp-u1-20261111/claude/$Script"
wsl.exe --distribution Debian --user root --exec python3 $lab ssh bash $dst $Args1
