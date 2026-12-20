# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
param([string]$Local, [string]$Name)
# push a file from D:\WSL\g4b2-xfer to the U1 guest's claude/ folder; both names are relative (D:\WSL\g4b2-xfer\NAME,
# guest claude/NAME). A refused or failed push stops the caller (throw), so a run cannot go on with the guest's old file.
if ($Local -match '[:\\/]' -or $Name -match '[:\\/]') { throw "u1push: give names relative to D:\WSL\g4b2-xfer, not paths ($Local, $Name)" }
if (-not (Test-Path -LiteralPath "D:\WSL\g4b2-xfer\$Local")) { throw "u1push: no D:\WSL\g4b2-xfer\$Local" }
$lab = '/mnt/d/DeepThought/Projects/WineExplorer/scripts/lab/uwp/owned-lab.py'
$out = & { $ErrorActionPreference = 'Continue'; wsl.exe --distribution Debian --user root --exec python3 $lab push "/mnt/d/WSL/g4b2-xfer/$Local" "/home/debian/uwp-u1-20261111/claude/$Name" 2>&1 }
if ($LASTEXITCODE -ne 0) { throw "u1push: push of $Local failed (exit $LASTEXITCODE): $(($out | Select-Object -Last 2) -join ' ')" }
Write-Host "pushed $Local"
$out
