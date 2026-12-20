# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
$pad = $PSScriptRoot
$o = powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$pad\shim-quick-cp.ps1" -BaseZip xamlshim-0.3.14-win-x64.zip
"build rc $LASTEXITCODE"
$o | Where-Object { $_ -match ': error |files differ' } | Select-Object -Unique
$q = "$pad\quickpub-cp\XamlShim"
Get-ChildItem "$q\Assets\Fonts" | ForEach-Object { "$($_.Name) $($_.Length)" }
$r = Start-Process "$q\XamlShim.exe" -ArgumentList '--selftest', "`"$pad\selftest-acc.txt`"" -Wait -PassThru -NoNewWindow
"selftest exit $($r.ExitCode)"
Get-Content "$pad\selftest-acc.txt" | Select-String 'accent|FAIL|failed' | ForEach-Object { $_.Line }
