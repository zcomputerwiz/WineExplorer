# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Oracle run of the settings test on Windows (two processes of one package change LocalSettings, a third reads):
# install the signed package made by package.ps1, start ViewSettingsA, wait for its WAITING line, start ViewSettingsB
# and wait for both to end, start ViewSettingsRead, copy the three outputs (settingsa.txt, settingsb.txt,
# settingsread.txt), remove the package. The certificate must already be trusted (not done here).
[CmdletBinding()]
param([Parameter(Mandatory)][string]$WorkDirectory, [Parameter(Mandatory)][string]$ResultsDirectory, [switch]$Execute)
$ErrorActionPreference = 'Stop'
$work = [IO.Path]::GetFullPath($WorkDirectory)
$results = [IO.Path]::GetFullPath($ResultsDirectory)
if ($results.StartsWith($work.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) -or $results -eq $work) { throw 'ResultsDirectory must be outside WorkDirectory.' }
Write-Host 'Add-AppxPackage, activate ViewSettingsA, ViewSettingsB and ViewSettingsRead, read the outputs, Remove-AppxPackage.'
if (-not $Execute) { return }
if (Test-Path -LiteralPath $results) { throw 'ResultsDirectory must not already exist.' }
$state = Get-Content -LiteralPath (Join-Path $work 'state.json') -Raw | ConvertFrom-Json
if ($state.WorkDirectory -ne $work) { throw 'Work directory does not match package state.' }
if (Get-AppxPackage -Name $state.Name) { throw 'A package with this name is already installed for this user.' }
New-Item -ItemType Directory -Path $results | Out-Null
$launcher = Join-Path $PSScriptRoot "..\u1_0\build\$($state.Architecture)\launcher.exe"
$installed = $null
try {
    Add-AppxPackage -Path (Join-Path $work 'view.appx') -ErrorAction Stop
    $installed = @(Get-AppxPackage -Name $state.Name)[0]
    $folder = Join-Path $env:LOCALAPPDATA "Packages\$($installed.PackageFamilyName)\AC"
    function Start-View([string]$App, [string]$Mode) {
        $file = Join-Path $folder "view-$Mode.txt"
        if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file }
        try { & $launcher ($installed.PackageFamilyName + '!' + $App) $Mode 'unused' $installed.PackageFullName 2>&1 | ForEach-Object { Write-Host $_ } } catch { Write-Host "launcher: $($_.Exception.Message)" }
        $file
    }
    function Wait-Line([string]$File, [string]$Pattern, [int]$Seconds) {
        $deadline = (Get-Date).AddSeconds($Seconds)
        while ((Get-Date) -lt $deadline) {
            if ((Test-Path -LiteralPath $File) -and (Select-String -LiteralPath $File -Pattern $Pattern -Quiet)) { return $true }
            Start-Sleep -Milliseconds 200
        }
        Write-Host "no line $Pattern in $File within $Seconds s"
        $false
    }
    # A is started without waiting for its launcher: ActivateApplication returns only when A's wait is over (A shows
    # no view), and B must run while A waits
    $a = Join-Path $folder 'view-settingsa.txt'
    if (Test-Path -LiteralPath $a) { Remove-Item -LiteralPath $a }
    $first = Start-Process -FilePath $launcher -ArgumentList ($installed.PackageFamilyName + '!ViewSettingsA'), 'settingsa', 'unused', $installed.PackageFullName -WindowStyle Hidden -PassThru
    if (Wait-Line $a '^WAITING' 30) {
        $b = Start-View 'ViewSettingsB' 'settingsb'
        Wait-Line $b '^Uninitialize' 30 | Out-Null
    }
    Wait-Line $a '^Uninitialize' 45 | Out-Null
    if (-not $first.WaitForExit(40000)) { Write-Host "A's launcher still runs"; $first.Kill() }
    $r = Start-View 'ViewSettingsRead' 'settingsread'
    Wait-Line $r '^Uninitialize' 30 | Out-Null
    # the stress row: W1 waits for W2's marker, both write from a common start time, a third process counts
    $w1 = Join-Path $folder 'view-settingsw1.txt'
    if (Test-Path -LiteralPath $w1) { Remove-Item -LiteralPath $w1 }
    $first = Start-Process -FilePath $launcher -ArgumentList ($installed.PackageFamilyName + '!ViewSettingsW1'), 'settingsw1', 'unused', $installed.PackageFullName -WindowStyle Hidden -PassThru
    if (Wait-Line $w1 '^WAITING' 60) {
        $w2 = Start-View 'ViewSettingsW2' 'settingsw2'
        Wait-Line $w2 '^Uninitialize' 120 | Out-Null
    }
    Wait-Line $w1 '^Uninitialize' 120 | Out-Null
    if (-not $first.WaitForExit(40000)) { Write-Host "W1's launcher still runs"; $first.Kill() }
    $c = Start-View 'ViewSettingsCount' 'settingscount'
    Wait-Line $c '^Uninitialize' 60 | Out-Null
    Start-Sleep -Seconds 2
    foreach ($mode in 'settingsa', 'settingsb', 'settingsread', 'settingsw1', 'settingsw2', 'settingscount') {
        $file = Join-Path $folder "view-$mode.txt"
        if (Test-Path -LiteralPath $file) { Copy-Item -LiteralPath $file -Destination (Join-Path $results "$mode.txt") } else { Write-Host "${mode}: no output in $folder" }
    }
} finally {
    if ($installed) { Remove-AppxPackage -Package $installed.PackageFullName -ErrorAction Stop }
}
