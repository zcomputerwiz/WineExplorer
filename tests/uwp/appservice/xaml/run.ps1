# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Oracle run of the XAML provider probe on Windows: package xamlsvc.exe from BuildDirectory (signed with an existing
# CurrentUser\My certificate whose subject is the publisher, already trusted), install it, launch the Client through
# the U1.0 launcher, wait for its two opens, follow the package's processes for a while, copy every output, remove
# the package. results.txt: the sorted RESULT lines of all outputs, each with its role.
[CmdletBinding()]
param(
    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9.-]{2,49}$')][string]$Name = 'WineExplorer.AppSvcXaml',
    [string]$Publisher = 'CN=WineExplorer U1 Oracle',
    [ValidateSet('x64','x86')][string]$Architecture = 'x64',
    [Parameter(Mandatory)][string]$BuildDirectory,
    [Parameter(Mandatory)][string]$WorkDirectory,
    [Parameter(Mandatory)][string]$Launcher,
    [Parameter(Mandatory)][ValidatePattern('^[0-9A-F]{40}$')][string]$CertificateThumbprint
)
$ErrorActionPreference = 'Stop'
$tools = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64'
$build = [IO.Path]::GetFullPath($BuildDirectory)
$work = [IO.Path]::GetFullPath($WorkDirectory)
if (Test-Path -LiteralPath $work) { throw 'WorkDirectory must not already exist.' }
if (Get-AppxPackage -Name $Name) { throw 'A package with this name is already installed for this user.' }
$cert = Get-Item -LiteralPath "Cert:\CurrentUser\My\$CertificateThumbprint"
if ($cert.Subject -ne $Publisher -or $cert.NotAfter -lt (Get-Date)) { throw 'The certificate does not match the publisher or has expired.' }
$stage = Join-Path $work 'stage'
New-Item -ItemType Directory -Path $stage | Out-Null
Copy-Item -LiteralPath (Join-Path $build 'xamlsvc.exe') -Destination $stage
Copy-Item -LiteralPath (Join-Path $build 'xamlsvc.exe') -Destination (Join-Path $stage 'provider.exe')
Add-Type -AssemblyName System.Drawing
foreach ($image in @(@('logo.png', 150), @('small.png', 44))) {
    $bitmap = New-Object System.Drawing.Bitmap ([int]$image[1]), ([int]$image[1])
    try { $bitmap.Save((Join-Path $stage $image[0]), [System.Drawing.Imaging.ImageFormat]::Png) } finally { $bitmap.Dispose() }
}
$manifest = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'AppxManifest.xml') -Raw
foreach ($entry in @{ '@NAME@' = $Name; '@PUBLISHER@' = $Publisher; '@VERSION@' = '1.0.0.0'; '@ARCH@' = $Architecture }.GetEnumerator()) {
    $manifest = $manifest.Replace($entry.Key, [Security.SecurityElement]::Escape($entry.Value))
}
[IO.File]::WriteAllText((Join-Path $stage 'AppxManifest.xml'), $manifest, (New-Object Text.UTF8Encoding $false))
$package = Join-Path $work 'xamlsvc.appx'
& "$tools\makeappx.exe" pack /d $stage /p $package /o | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'MakeAppx failed' }
& "$tools\signtool.exe" sign /q /fd SHA256 /sha1 $CertificateThumbprint $package
if ($LASTEXITCODE -ne 0) { throw 'SignTool failed' }

$results = Join-Path $work 'results'
New-Item -ItemType Directory -Path $results | Out-Null
$log = Join-Path $results 'processes.txt'
function Note([string]$text) { Add-Content -LiteralPath $log -Value $text; Write-Host $text }
$installed = $null
try {
    Add-AppxPackage -Path $package -ErrorAction Stop
    $installed = @(Get-AppxPackage -Name $Name)[0]
    $root = $installed.InstallLocation.TrimEnd('\') + '\'
    $local = Join-Path $env:LOCALAPPDATA "Packages\$($installed.PackageFamilyName)\LocalState"
    New-Item -ItemType Directory -Force -Path $local | Out-Null
    $start = Get-Date
    try { & $Launcher ($installed.PackageFamilyName + '!Client') 'run' 'unused' $installed.PackageFullName 2>&1 | ForEach-Object { Note "launcher: $_" } }
    catch { Note "launcher failed: $_" }
    # the client's two opens take about 10 s; then the package's processes for up to 30 s more
    $done = $false
    while (((Get-Date) - $start).TotalSeconds -lt 60) {
        $client = Get-ChildItem -LiteralPath $local -Filter 'xaml-client-*.txt' -ErrorAction SilentlyContinue
        if ($client -and (Select-String -LiteralPath $client.FullName -Pattern 'CLIENT-DONE' -Quiet)) { $done = $true; break }
        Start-Sleep -Milliseconds 500
    }
    Note ("client done: {0} after {1:n1} s" -f $done, ((Get-Date) - $start).TotalSeconds)
    $seen = @{}
    $t = Get-Date
    while (((Get-Date) - $t).TotalSeconds -lt 30) {
        $alive = @(Get-Process | Where-Object { $_.Path -and $_.Path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) })
        foreach ($p in $alive) { $seen[$p.Id] = [IO.Path]::GetFileName($p.Path) }
        if (-not $alive) { break }
        Start-Sleep -Milliseconds 500
    }
    Note ("processes seen: {0}; alive after {1:n1} s: {2}" -f (($seen.GetEnumerator() | ForEach-Object { "$($_.Key) $($_.Value)" }) -join ', '),
        ((Get-Date) - $t).TotalSeconds, (@(Get-Process | Where-Object { $_.Path -and $_.Path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) }) | ForEach-Object { $_.Id }) -join ' ')
    Copy-Item -Path (Join-Path $local 'xaml-*.txt') -Destination $results
}
finally {
    if ($installed) {
        Get-Process | Where-Object { $_.Path -and $_.Path.StartsWith($installed.InstallLocation, [StringComparison]::OrdinalIgnoreCase) } | Stop-Process -Force -ErrorAction SilentlyContinue
        Remove-AppxPackage -Package $installed.PackageFullName
    }
}
$lines = foreach ($f in Get-ChildItem -LiteralPath $results -Filter 'xaml-*.txt') {
    $r = ($f.Name -split '-')[1]
    Get-Content -LiteralPath $f.FullName | Where-Object { $_ -like 'RESULT *' } | ForEach-Object { "$r $_" }
}
$lines | Sort-Object | Set-Content -LiteralPath (Join-Path $results 'results.txt')
Write-Output "RUN-OK $results"
