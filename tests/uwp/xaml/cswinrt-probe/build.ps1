# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Builds the C#/WinRT probe (Native AOT: needs the Visual Studio C++ tools) and packs it with cx-probe's identity, so that the
# runners of cx-probe take it: OUT\tests\uwp\xaml\cx-probe\build\package\XamlProbe_VERSION_x64_Test\XamlProbe_VERSION_x64.msix.
# usage: build.ps1 -Out DIR -Thumbprint SIGNING-CERTIFICATE [-Version 1.0.200.0]
param([Parameter(Mandatory)][string]$Out, [Parameter(Mandatory)][string]$Thumbprint, [string]$Version = '1.0.200.0')
$ErrorActionPreference = 'Stop'
$env:PATH = "$env:LOCALAPPDATA\Microsoft\dotnet;${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer;$env:PATH"
$kit = "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.26100.0\x64"
$stage = Join-Path $Out 'stage'
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
& { $ErrorActionPreference = 'Continue'; dotnet publish (Join-Path $PSScriptRoot 'CsProbe.csproj') -c Release -o $stage -v q -nologo 2>&1 | ForEach-Object { "$_" } }
if ($LASTEXITCODE) { throw 'dotnet publish failed' }
Remove-Item (Join-Path $stage '*.pdb') -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force (Join-Path $stage 'Assets') | Out-Null
Add-Type -AssemblyName System.Drawing
foreach ($n in @('Logo', 150), @('Small', 44), @('Store', 50)) {
    $b = New-Object Drawing.Bitmap $n[1], $n[1]
    $g = [Drawing.Graphics]::FromImage($b); $g.Clear([Drawing.Color]::SteelBlue); $g.Dispose()
    $b.Save((Join-Path $stage "Assets\$($n[0]).png")); $b.Dispose()
}
[IO.File]::WriteAllText((Join-Path $stage 'AppxManifest.xml'), @"
<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10" xmlns:uap="http://schemas.microsoft.com/appx/manifest/uap/windows10" IgnorableNamespaces="uap">
  <Identity Name="WineExplorer.XamlProbe" Publisher="CN=WineExplorer U1 Oracle" Version="$Version" ProcessorArchitecture="x64" />
  <Properties><DisplayName>XamlProbe</DisplayName><PublisherDisplayName>WineExplorer</PublisherDisplayName><Logo>Assets\Store.png</Logo></Properties>
  <Dependencies><TargetDeviceFamily Name="Windows.Universal" MinVersion="10.0.17763.0" MaxVersionTested="10.0.26100.0" /></Dependencies>
  <Resources><Resource Language="en-us" /></Resources>
  <Applications>
    <Application Id="App" Executable="XamlProbe.exe" EntryPoint="CsProbe.App">
      <uap:VisualElements DisplayName="XamlProbe" Description="C#/WinRT probe" BackgroundColor="transparent" Square150x150Logo="Assets\Logo.png" Square44x44Logo="Assets\Small.png" />
    </Application>
  </Applications>
</Package>
"@)
$dir = Join-Path $Out "tests\uwp\xaml\cx-probe\build\package\XamlProbe_${Version}_x64_Test"
New-Item -ItemType Directory -Force $dir | Out-Null
$msix = Join-Path $dir "XamlProbe_${Version}_x64.msix"
& "$kit\makeappx.exe" pack /o /d $stage /p $msix | Select-Object -Last 1
if ($LASTEXITCODE) { throw 'makeappx failed' }
& "$kit\signtool.exe" sign /fd SHA256 /sha1 $Thumbprint $msix | Select-Object -Last 1
if ($LASTEXITCODE) { throw 'signtool failed' }
"package $msix, $([int]((Get-Item $msix).Length / 1KB)) kB"
