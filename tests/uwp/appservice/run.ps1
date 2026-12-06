# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Oracle run of the app services probe on Windows: install WorkDirectory\appsvc.appx (package.ps1; its certificate must
# already be trusted), launch the Client application through the U1.0 launcher, wait for its checks (they start the
# provider and the full-trust companion), run companion.exe once without package identity, follow the package's
# processes until they end, copy every output file, remove the package. results.txt: the sorted RESULT lines of all
# outputs, each with its source (client, provider, companion-first, companion-second, unpackaged); processes.txt: how
# long each process of the package lived after the checks; stable.txt: results.txt without the per-connection lines,
# compared with -Expected (expected-default.txt, expected-single-declarer.txt for package.ps1 -NoClientService).
[CmdletBinding()]
param([Parameter(Mandatory)][string]$WorkDirectory, [Parameter(Mandatory)][string]$ResultsDirectory,
      [Parameter(Mandatory)][string]$Launcher, [string]$Expected)
$ErrorActionPreference = 'Stop'
$work = [IO.Path]::GetFullPath($WorkDirectory)
$results = [IO.Path]::GetFullPath($ResultsDirectory)
if (Test-Path -LiteralPath $results) { throw 'ResultsDirectory must not already exist.' }
$state = Get-Content -LiteralPath (Join-Path $work 'state.json') -Raw | ConvertFrom-Json
if (Get-AppxPackage -Name $state.Name) { throw 'A package with this name is already installed for this user.' }
New-Item -ItemType Directory -Path $results | Out-Null
$log = Join-Path $results 'processes.txt'
function Note([string]$text) { Add-Content -LiteralPath $log -Value $text; Write-Host $text }

function Wait-PackageIdle([string]$root, [string]$label, [int]$seconds) {
    $seen = @{}
    $start = Get-Date
    while (((Get-Date) - $start).TotalSeconds -lt $seconds) {
        $alive = @(Get-Process | Where-Object { $_.Path -and $_.Path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) })
        foreach ($p in $alive) { if (-not $seen.ContainsKey($p.Id)) { $seen[$p.Id] = [IO.Path]::GetFileName($p.Path) } }
        foreach ($id in @($seen.Keys)) {
            if (-not ($alive | Where-Object Id -eq $id) -and $seen[$id] -notlike 'gone*') {
                Note ("{0}: pid {1} ({2}) gone after {3:n1} s" -f $label, $id, $seen[$id], ((Get-Date) - $start).TotalSeconds)
                $seen[$id] = 'gone'
            }
        }
        if (-not $alive) { Note ("{0}: no process of the package after {1:n1} s" -f $label, ((Get-Date) - $start).TotalSeconds); return }
        # a process whose threads are all suspended (the system's lifetime manager) counts as idle
        $running = @($alive | Where-Object { @($_.Threads | Where-Object { $_.WaitReason -ne 'Suspended' }).Count -gt 0 })
        foreach ($p in $alive) {
            if ($running -notcontains $p -and $seen[$p.Id] -notlike '*suspended') {
                Note ("{0}: pid {1} ({2}) suspended after {3:n1} s" -f $label, $p.Id, $seen[$p.Id], ((Get-Date) - $start).TotalSeconds)
                $seen[$p.Id] += ' suspended'
            }
        }
        if (-not $running) { Note ("{0}: every process of the package suspended after {1:n1} s" -f $label, ((Get-Date) - $start).TotalSeconds); return }
        Start-Sleep -Milliseconds 500
    }
    Note ("{0}: still running after {1} s: {2}" -f $label, $seconds, (($seen.GetEnumerator() | Where-Object Value -notlike 'gone*' | ForEach-Object { "$($_.Key) $($_.Value)" }) -join ', '))
}

$installed = $null
try {
    Add-AppxPackage -Path (Join-Path $work 'appsvc.appx') -ErrorAction Stop
    $installed = @(Get-AppxPackage -Name $state.Name)[0]
    $root = $installed.InstallLocation.TrimEnd('\') + '\'
    $local = Join-Path $env:LOCALAPPDATA "Packages\$($installed.PackageFamilyName)\LocalState"
    New-Item -ItemType Directory -Force -Path $local | Out-Null
    Get-ChildItem -LiteralPath $local -Filter *.txt | Remove-Item

    $start = Get-Date
    try { & $Launcher ($installed.PackageFamilyName + '!Client') 'run' 'unused' $installed.PackageFullName 2>&1 | ForEach-Object { Note "launcher: $_" } }
    catch { Note "launcher: $($_.Exception.Message)" }
    Note ("launcher returned {0} after {1:n1} s" -f $LASTEXITCODE, ((Get-Date) - $start).TotalSeconds)
    $deadline = (Get-Date).AddSeconds(120)
    while ((Get-Date) -lt $deadline -and -not (Get-ChildItem -LiteralPath $local -Filter 'client-*.txt' | Select-String -Pattern '^DONE' -Quiet)) { Start-Sleep -Milliseconds 300 }
    Note ("client checks done after {0:n1} s" -f ((Get-Date) - $start).TotalSeconds)
    Wait-PackageIdle $root 'after the client' 180

    # a desktop program without package identity
    $unpackaged = Join-Path $results 'unpackaged.txt'
    $p = Start-Process -FilePath (Join-Path $state.BuildDirectory 'companion.exe') -ArgumentList @('unpackaged', $installed.PackageFamilyName, "`"$unpackaged`"") -PassThru
    if (-not $p.WaitForExit(60000)) { Note 'unpackaged companion: still running after 60 s'; $p.Kill() }
    Note "unpackaged companion exit $($p.ExitCode)"
    Wait-PackageIdle $root 'after the unpackaged companion' 180

    # a process still running keeps its file open for writing: copy what can be read
    foreach ($file in Get-ChildItem -LiteralPath $local -Filter *.txt) {
        try {
            $stream = [IO.File]::Open($file.FullName, 'Open', 'Read', 'ReadWrite')
            try { $copy = [IO.File]::Create((Join-Path $results $file.Name)); try { $stream.CopyTo($copy) } finally { $copy.Dispose() } } finally { $stream.Dispose() }
        } catch { Note "cannot copy $($file.Name): $($_.Exception.Message)" }
    }
} finally {
    if ($installed) { Remove-AppxPackage -Package $installed.PackageFullName -ErrorAction Continue }
}

$lines = foreach ($file in Get-ChildItem -LiteralPath $results -Filter *.txt | Where-Object Name -ne 'processes.txt') {
    $source = $file.BaseName -replace '^(client|provider)-\d+$', '$1'
    Get-Content -LiteralPath $file.FullName | Where-Object { $_ -like 'RESULT *' } | ForEach-Object { "$source $($_.Substring(7))" }
}
$sorted = $lines | Sort-Object { $_ } -CaseSensitive
[IO.File]::WriteAllLines((Join-Path $results 'results.txt'), [string[]]$sorted, (New-Object Text.UTF8Encoding $false))
# the order in which the system delivers connections (and whether a refused open shows up as one) varies between runs
# and architectures: stable.txt leaves out the per-connection lines and the connection numbers
$stable = @($sorted | Where-Object { $_ -notmatch '_conn\d+_|^client (provider|second_connection)_conn ' })
[IO.File]::WriteAllLines((Join-Path $results 'stable.txt'), [string[]]$stable, (New-Object Text.UTF8Encoding $false))
Write-Output "RUN-OK $results ($($sorted.Count) results, $($stable.Count) stable)"
if ($Expected) {
    $differences = @(Compare-Object (Get-Content -LiteralPath $Expected) $stable -CaseSensitive)
    foreach ($d in $differences) { Write-Output "$(if ($d.SideIndicator -eq '<=') { 'missing' } else { 'unexpected' }) $($d.InputObject)" }
    if ($differences) { Write-Output "RUN-DIFFERS from $Expected"; exit 1 } else { Write-Output "RUN-MATCHES $Expected" }
}
