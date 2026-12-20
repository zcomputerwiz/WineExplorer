# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# host: a quick XamlShim build for the lab: the ABI again only when classes.txt or the generator changed, an incremental
# publish into WEX_LAB_SCRATCH\quickpub-cp\XamlShim, the classes list the component writes, and quick.tar with the files
# that differ from the base release zip (the one the lab's base prefix was made from; in WEX_LAB_SCRATCH).
# usage: shim-quick-cp.ps1 -BaseZip xamlshim-0.3.14-win-x64.zip
param([Parameter(Mandatory)][string]$BaseZip)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\lab-common-1217.ps1"
$pad = $LabScratch
if (Test-LabInRepo $pad) { throw "the scratch folder $pad is inside a git repository" }
$wex = 'D:\DeepThought\uno-xbg\wex'
$env:PATH = "$env:LOCALAPPDATA\Microsoft\dotnet;$env:PATH"
$abi = Join-Path $wex 'XamlShim\Abi.g.cs'
$inputs = @(Get-Item (Join-Path $wex 'WinmdGen\classes.txt')) + @(Get-ChildItem (Join-Path $wex 'WinmdGen') -Filter *.cs)
if (-not (Test-Path $abi) -or ($inputs | Where-Object { $_.LastWriteTime -gt (Get-Item $abi).LastWriteTime })) {
    Write-Host 'generating the ABI'
    & (Join-Path $wex 'generate.ps1') | Out-Null
}
$dir = Join-Path $pad 'quickpub-cp\XamlShim'
dotnet publish (Join-Path $wex 'XamlShim') -c Release -f net10.0-desktop -r win-x64 --self-contained -o $dir -nologo -v q
if ($LASTEXITCODE -ne 0) { throw 'dotnet publish failed' }
$list = Join-Path $dir 'classes.txt'
$p = Start-Process -FilePath (Join-Path $dir 'XamlShim.exe') -ArgumentList '--classes', "`"$list`"" -Wait -PassThru -NoNewWindow
if ($p.ExitCode -ne 0) { throw 'XamlShim --classes failed' }
python -I (Join-Path $PSScriptRoot 'quick-pack.py') $dir (Join-Path $pad $BaseZip) (Join-Path $pad 'quick.tar')
if ($LASTEXITCODE -ne 0) { throw 'quick-pack failed' }
