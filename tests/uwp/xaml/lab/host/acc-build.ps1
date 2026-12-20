# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# the x64 XamlShim of D:\DeepThought\uno-xbg, published into WEX_LAB_SCRATCH\quickpub-cp (shim-quick-cp.ps1) and
# self-tested (WEX_LAB_SCRATCH\selftest-acc.txt); the base zip xamlshim-0.3.14-win-x64.zip must be in WEX_LAB_SCRATCH
. "$PSScriptRoot\lab-common-1217.ps1"
if (Test-LabInRepo $LabScratch) { throw "the scratch folder $LabScratch is inside a git repository" }
$o = powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\shim-quick-cp.ps1" -BaseZip xamlshim-0.3.14-win-x64.zip
"build rc $LASTEXITCODE"
$o | Where-Object { $_ -match ': error |files differ' } | Select-Object -Unique
$q = "$LabScratch\quickpub-cp\XamlShim"
Get-ChildItem "$q\Assets\Fonts" | ForEach-Object { "$($_.Name) $($_.Length)" }
$r = Start-Process "$q\XamlShim.exe" -ArgumentList '--selftest', "`"$LabScratch\selftest-acc.txt`"" -Wait -PassThru -NoNewWindow
"selftest exit $($r.ExitCode)"
Get-Content "$LabScratch\selftest-acc.txt" | Select-String 'accent|FAIL|failed' | ForEach-Object { $_.Line }
