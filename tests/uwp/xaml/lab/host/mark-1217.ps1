# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# self-tests of the review of BXAML-14 (x64 only); -Both also builds x86 and packs xamlshim-it zips. Touches no WSL distribution
param([switch]$Both)
$i='D:\WSL\g4b2-xfer\items'; $s='C:\Users\Owner\AppData\Local\Temp\claude\f10dd599a76cdd8a\cc6dd05f-7e73-49f2-be6b-aa4119777252\scratchpad'
$env:PATH = "$env:LOCALAPPDATA\Microsoft\dotnet;$env:PATH"; $log="$env:TEMP\xamlshim.txt"
& { $ErrorActionPreference='Continue'
$start=Get-Date
if ($Both) { & "$i\gp-np.ps1" -NoEdit -NoProbe } else { & "$s\acc-build.ps1" > "$i\mark.log"; Get-Content "$i\mark.log" | Select-String 'rc|exit|: error' | ForEach-Object Line }
foreach ($f in 'selftest-acc.txt','selftest-x86.txt') { if (-not $Both -and $f -match 'x86') { continue }; "## $f"; Get-Content "$s\$f" | Select-String 'marked rows|a handler (selects|gives)|FAIL|\d failed|xception' | ForEach-Object Line }
if ((Test-Path $log) -and (Get-Item $log).LastWriteTime -gt $start) { Get-Content $log | Select-String 'trial:' | Select-Object -Last 8 | ForEach-Object Line } else { "no log at $log" } }
exit 0
