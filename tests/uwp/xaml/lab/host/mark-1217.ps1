# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# the quick loop: the x64 XamlShim self-tests (acc-build.ps1) and the shim log's trial lines. Touches no WSL distribution.
# Both widths and the zips: build-np.ps1 (or the cycle).
. "$PSScriptRoot\lab-common-1217.ps1"
$env:PATH = "$env:LOCALAPPDATA\Microsoft\dotnet;$env:PATH"; $log = "$env:TEMP\xamlshim.txt"
& { $ErrorActionPreference = 'Continue'
$start = Get-Date
& "$PSScriptRoot\acc-build.ps1" > "$LabItems\mark.log"; Get-Content "$LabItems\mark.log" | Select-String 'rc|exit|: error' | ForEach-Object Line
"## selftest-acc.txt"; Get-Content "$LabScratch\selftest-acc.txt" | Select-String 'marked rows|a handler (selects|gives)|FAIL|\d failed|xception' | ForEach-Object Line
if ((Test-Path $log) -and (Get-Item $log).LastWriteTime -gt $start) { Get-Content $log | Select-String 'trial:' | Select-Object -Last 8 | ForEach-Object Line } else { "no log at $log" } }
exit 0
