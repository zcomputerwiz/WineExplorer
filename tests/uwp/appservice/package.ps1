# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Builds the signed app services probe package (appsvc.exe, companion.exe from BuildDirectory) into WorkDirectory\appsvc.appx,
# signed with an existing certificate of CurrentUser\My whose subject is the publisher (trusting it is the owner's step).
[CmdletBinding()]
param(
    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9.-]{2,49}$')][string]$Name = 'WineExplorer.AppSvc',
    [string]$Publisher = 'CN=WineExplorer U1 Oracle',
    [ValidatePattern('^\d+\.\d+\.\d+\.\d+$')][string]$Version = '1.0.0.0',
    [ValidateSet('x64','x86')][string]$Architecture = 'x64',
    [Parameter(Mandatory)][string]$BuildDirectory,
    [Parameter(Mandatory)][string]$WorkDirectory,
    [Parameter(Mandatory)][ValidatePattern('^[0-9A-F]{40}$')][string]$CertificateThumbprint,
    [switch]$ProviderFirst,   # variant: the Provider application first in the manifest
    [switch]$NoClientService, # variant: the Client application declares no service of its own
    [switch]$DuplicateService,# variant: the Provider declares the Client's service name too
    [switch]$LargeSizes,      # variant: the Client also sends 32 and 64 MB messages
    [switch]$ExtraFullTrust,  # variant: the Client also measures phase 5's open full-trust cases
    [switch]$NoRunFullTrust,  # variant: the manifest declares the full-trust extension without runFullTrust
    # variant: another application id (letters, digits and dots, as the manifest schema allows), for the host pick's
    # compare: with Cl.z, an ordinal or plain linguistic compare puts the Provider first ('.' sorts low), a compare
    # that ignores symbols puts the Client first (Clz after Client)
    [ValidatePattern('^[A-Za-z][A-Za-z0-9]*(\.[A-Za-z][A-Za-z0-9]*)*$')][ValidateLength(1, 64)][string]$ProviderId = 'Provider'
)
$ErrorActionPreference = 'Stop'
$tools = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64'
$build = [IO.Path]::GetFullPath($BuildDirectory)
$work = [IO.Path]::GetFullPath($WorkDirectory)
if (Test-Path -LiteralPath $work) { throw 'WorkDirectory must not already exist.' }
foreach ($exe in 'appsvc.exe', 'companion.exe') { if (-not (Test-Path -LiteralPath (Join-Path $build $exe))) { throw "Build $exe first." } }
$cert = Get-Item -LiteralPath "Cert:\CurrentUser\My\$CertificateThumbprint"
if ($cert.Subject -ne $Publisher -or $cert.NotAfter -lt (Get-Date)) { throw 'The certificate does not match the publisher or has expired.' }
New-Item -ItemType Directory -Path $work | Out-Null
$stage = Join-Path $work 'stage'
New-Item -ItemType Directory -Path $stage | Out-Null
Copy-Item -LiteralPath (Join-Path $build 'appsvc.exe'), (Join-Path $build 'companion.exe') -Destination $stage
Copy-Item -LiteralPath (Join-Path $build 'appsvc.exe') -Destination (Join-Path $stage 'provider.exe')   # the Provider application's
if ($LargeSizes) { Set-Content -LiteralPath (Join-Path $stage 'large-sizes') -Value 'appsvc.exe sends 32 and 64 MB messages' }
if ($ExtraFullTrust) { Set-Content -LiteralPath (Join-Path $stage 'extra-fulltrust') -Value 'appsvc.exe runs the extra full-trust launches' }
Add-Type -AssemblyName System.Drawing
foreach ($image in @(@('logo.png', 150), @('small.png', 44))) {
    $bitmap = New-Object System.Drawing.Bitmap ([int]$image[1]), ([int]$image[1])
    try { $bitmap.Save((Join-Path $stage $image[0]), [System.Drawing.Imaging.ImageFormat]::Png) } finally { $bitmap.Dispose() }
}
$manifest = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'AppxManifest.xml') -Raw
foreach ($entry in @{ '@NAME@' = $Name; '@PUBLISHER@' = $Publisher; '@VERSION@' = $Version; '@ARCH@' = $Architecture }.GetEnumerator()) {
    $manifest = $manifest.Replace($entry.Key, [Security.SecurityElement]::Escape($entry.Value))
}
if ($NoClientService) {
    $manifest = $manifest.Replace('        <uap:Extension Category="windows.appService"><uap:AppService Name="com.wineexplorer.self" /></uap:Extension>' + "`n", '')
    $manifest = $manifest.Replace('        <uap:Extension Category="windows.appService"><uap:AppService Name="com.wineexplorer.self" /></uap:Extension>' + "`r`n", '')
    if ($manifest.Contains('com.wineexplorer.self')) { throw 'the client service declaration was not removed' }
}
if ($NoRunFullTrust) {
    $manifest = $manifest.Replace('<Capabilities><rescap:Capability Name="runFullTrust" /></Capabilities>', '')
    if ($manifest.Contains('runFullTrust')) { throw 'the runFullTrust capability was not removed' }
}
if ($DuplicateService) {
    $manifest = $manifest.Replace('<uap:AppService Name="com.wineexplorer.probe" /></uap:Extension>',
        '<uap:AppService Name="com.wineexplorer.probe" /></uap:Extension><uap:Extension Category="windows.appService"><uap:AppService Name="com.wineexplorer.self" /></uap:Extension>')
}
if ($ProviderId -ne 'Provider') { $manifest = $manifest.Replace('<Application Id="Provider"', "<Application Id=`"$ProviderId`"") }
if ($ProviderFirst) {
    $provider = [regex]::Match($manifest, '(?s)    <!-- hosts the probe service.*?</Application>\r?\n')
    if (-not $provider.Success) { throw 'Provider application not found in the manifest' }
    $manifest = $manifest.Remove($provider.Index, $provider.Length)
    $at = $manifest.IndexOf('    <!-- runs the checks')
    $manifest = $manifest.Insert($at, $provider.Value)
}
[IO.File]::WriteAllText((Join-Path $stage 'AppxManifest.xml'), $manifest, (New-Object Text.UTF8Encoding $false))
@{ Name = $Name; Publisher = $Publisher; Architecture = $Architecture; BuildDirectory = $build } |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $work 'state.json') -Encoding UTF8
$package = Join-Path $work 'appsvc.appx'
& "$tools\makeappx.exe" pack /d $stage /p $package /o | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'MakeAppx failed' }
& "$tools\signtool.exe" sign /q /fd SHA256 /sha1 $CertificateThumbprint $package
if ($LASTEXITCODE -ne 0) { throw 'SignTool failed' }
Write-Output "PACKAGE-OK $package"
