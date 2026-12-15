# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Oracle run of the XAML provider probe on Windows: package xamlsvc.exe from BuildDirectory twice (the main package
# with Client and Provider, and the Broken provider's package, Name + "Broken"), signed with an existing
# CurrentUser\My certificate whose subject is the publisher (already trusted), install both, launch the Client through
# the U1.0 launcher, wait for its opens, follow the packages' processes for a while, copy every output, remove the
# packages. results.txt: the sorted RESULT lines of all outputs, each with its role.
[CmdletBinding()]
param(
    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9.-]{2,43}$')][string]$Name = 'WineExplorer.AppSvcXaml',
    [string]$Publisher = 'CN=WineExplorer U1 Oracle',
    [ValidateSet('x64','x86')][string]$Architecture = 'x64',
    [Parameter(Mandatory)][string]$BuildDirectory,
    [Parameter(Mandatory)][string]$WorkDirectory,
    [Parameter(Mandatory)][string]$Launcher,
    [Parameter(Mandatory)][ValidatePattern('^[0-9A-F]{40}$')][string]$CertificateThumbprint,
    # probe: the main and Broken packages (expected-windows.txt); timing: the Slow package, its Timer launched
    # (expected-windows-timing.txt)
    [ValidateSet('probe','timing')][string]$Mode = 'probe'
)
$ErrorActionPreference = 'Stop'
$tools = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64'
$build = [IO.Path]::GetFullPath($BuildDirectory)
$work = [IO.Path]::GetFullPath($WorkDirectory)
if (Test-Path -LiteralPath $work) { throw 'WorkDirectory must not already exist.' }
$names = @(if ($Mode -eq 'timing') { "${Name}Slow"; "${Name}Lazy" } else { $Name; "${Name}Broken" })
foreach ($n in $names) { if (Get-AppxPackage -Name $n) { throw "A package named $n is already installed for this user." } }
$cert = Get-Item -LiteralPath "Cert:\CurrentUser\My\$CertificateThumbprint"
if ($cert.Subject -ne $Publisher -or $cert.NotAfter -lt (Get-Date)) { throw 'The certificate does not match the publisher or has expired.' }
Add-Type -AssemblyName System.Drawing

# one package: TEMPLATE with NAME, the executables EXES (name in the package = xamlsvc.exe)
function New-ProbePackage([string]$template, [string]$packageName, [string[]]$exes, [string]$tag) {
    $stage = Join-Path $work "stage-$tag"
    New-Item -ItemType Directory -Path $stage | Out-Null
    foreach ($e in $exes) { Copy-Item -LiteralPath (Join-Path $build 'xamlsvc.exe') -Destination (Join-Path $stage $e) }
    foreach ($image in @(@('logo.png', 150), @('small.png', 44))) {
        $bitmap = New-Object System.Drawing.Bitmap ([int]$image[1]), ([int]$image[1])
        try { $bitmap.Save((Join-Path $stage $image[0]), [System.Drawing.Imaging.ImageFormat]::Png) } finally { $bitmap.Dispose() }
    }
    $manifest = Get-Content -LiteralPath (Join-Path $PSScriptRoot $template) -Raw
    foreach ($entry in @{ '@NAME@' = $packageName; '@PUBLISHER@' = $Publisher; '@VERSION@' = '1.0.0.0'; '@ARCH@' = $Architecture }.GetEnumerator()) {
        $manifest = $manifest.Replace($entry.Key, [Security.SecurityElement]::Escape($entry.Value))
    }
    [IO.File]::WriteAllText((Join-Path $stage 'AppxManifest.xml'), $manifest, (New-Object Text.UTF8Encoding $false))
    $package = Join-Path $work "xamlsvc-$tag.appx"
    & "$tools\makeappx.exe" pack /d $stage /p $package /o | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'MakeAppx failed' }
    & "$tools\signtool.exe" sign /q /fd SHA256 /sha1 $CertificateThumbprint $package | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'SignTool failed' }
    return $package
}
New-Item -ItemType Directory -Path $work | Out-Null
if ($Mode -eq 'timing') {
    $packages = @(
        (New-ProbePackage 'AppxManifest-slow.xml' $names[0] @('timer.exe', 'slow.exe') 'slow'),
        (New-ProbePackage 'AppxManifest-lazy.xml' $names[1] @('lazy.exe') 'lazy'))
    $clientApp = 'Timer'; $clientRole = 'timer'; $limit = 600
} else {
    $packages = @(
        (New-ProbePackage 'AppxManifest.xml' $names[0] @('xamlsvc.exe', 'provider.exe') 'main'),
        (New-ProbePackage 'AppxManifest-broken.xml' $names[1] @('broken.exe') 'broken'))
    $clientApp = 'Client'; $clientRole = 'client'; $limit = 120
}

$results = Join-Path $work 'results'
New-Item -ItemType Directory -Path $results | Out-Null
$log = Join-Path $results 'processes.txt'
function Note([string]$text) { Add-Content -LiteralPath $log -Value $text; Write-Host $text }
$installed = @()
function Get-Alive { @(Get-Process | Where-Object { $p = $_; $p.Path -and ($installed | Where-Object { $p.Path.StartsWith($_.InstallLocation.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) }) }) }
try {
    foreach ($i in 0..($names.Count - 1)) {
        Add-AppxPackage -Path $packages[$i] -ErrorAction Stop
        $installed += @(Get-AppxPackage -Name $names[$i])[0]
    }
    $locals = foreach ($p in $installed) {
        $l = Join-Path $env:LOCALAPPDATA "Packages\$($p.PackageFamilyName)\LocalState"
        New-Item -ItemType Directory -Force -Path $l | Out-Null
        $l
    }
    $start = Get-Date
    try { & $Launcher ($installed[0].PackageFamilyName + '!' + $clientApp) 'run' 'unused' $installed[0].PackageFullName 2>&1 | ForEach-Object { Note "launcher: $_" } }
    catch { Note "launcher failed: $_" }
    # probe: the client's three opens take about 15 s, the Broken one up to 60 s (two 30 s limits); timing: the four
    # slow opens up to about 4 min, more if Windows waits; then the packages' processes for up to 30 s more
    $done = $false
    while (((Get-Date) - $start).TotalSeconds -lt $limit) {
        $client = Get-ChildItem -LiteralPath $locals[0] -Filter "xaml-$clientRole-*.txt" -ErrorAction SilentlyContinue
        if ($client -and (Select-String -LiteralPath $client.FullName -Pattern 'CLIENT-DONE' -Quiet)) { $done = $true; break }
        Start-Sleep -Milliseconds 500
    }
    Note ("client done: {0} after {1:n1} s" -f $done, ((Get-Date) - $start).TotalSeconds)
    $seen = @{}
    $t = Get-Date
    while (((Get-Date) - $t).TotalSeconds -lt 30) {
        $alive = Get-Alive
        foreach ($p in $alive) { $seen[$p.Id] = [IO.Path]::GetFileName($p.Path) }
        if (-not $alive) { break }
        Start-Sleep -Milliseconds 500
    }
    Note ("processes seen: {0}; alive after {1:n1} s: {2}" -f (($seen.GetEnumerator() | ForEach-Object { "$($_.Key) $($_.Value)" }) -join ', '),
        ((Get-Date) - $t).TotalSeconds, ((Get-Alive | ForEach-Object { $_.Id }) -join ' '))
    foreach ($l in $locals) { Copy-Item -Path (Join-Path $l 'xaml-*.txt') -Destination $results }
}
finally {
    Get-Alive | Stop-Process -Force -ErrorAction SilentlyContinue
    foreach ($p in $installed) { Remove-AppxPackage -Package $p.PackageFullName }
}
$lines = foreach ($f in Get-ChildItem -LiteralPath $results -Filter 'xaml-*.txt') {
    $r = ($f.Name -split '-')[1]
    Get-Content -LiteralPath $f.FullName | Where-Object { $_ -like 'RESULT *' } | ForEach-Object { "$r $_" }
}
$lines | Sort-Object | Set-Content -LiteralPath (Join-Path $results 'results.txt')
Write-Output "RUN-OK $results"
