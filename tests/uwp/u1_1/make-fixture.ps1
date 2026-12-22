# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Packs the U1.1 fixture for the Wine runners (run-fixture.sh) from this tree's builds: build\x64 and build\x86
# (build.ps1 -Execute, both architectures), build\payload (package.ps1 makes it) and ..\u1_0\build\<arch>\launcher.exe.
# Writes OUT.tar with SHA256SUMS over the files and SOURCES.sha256 over the sources (line endings as LF), so that a
# runner refuses a fixture built from other sources. Nothing is built here: a build older than its source is refused.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutTar)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$u10 = Join-Path $here '..\u1_0'
$stage = Join-Path ([IO.Path]::GetTempPath()) ("u11-fx-" + [Guid]::NewGuid().ToString('N'))
function Get-LfSha256([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path) | Where-Object { $_ -ne 13 }
    $sha = [Security.Cryptography.SHA256]::Create()
    ([BitConverter]::ToString($sha.ComputeHash([byte[]]$bytes)) -replace '-', '').ToLowerInvariant()
}
$sources = @{ 'view.cpp' = (Join-Path $here 'view.cpp'); 'plm.cpp' = (Join-Path $here 'plm.cpp'); 'launcher.cpp' = (Join-Path $u10 'launcher.cpp') }
foreach ($arch in 'x64', 'x86') {
    $view = Join-Path $here "build\$arch\view.exe"
    $launcher = Join-Path $u10 "build\$arch\launcher.exe"
    foreach ($f in $view, $launcher) { if (-not (Test-Path -LiteralPath $f)) { throw "no $f (build.ps1 -Architecture $arch -Execute)" } }
    foreach ($s in 'view.cpp', 'plm.cpp') {
        if ((Get-Item -LiteralPath $sources[$s]).LastWriteTimeUtc -gt (Get-Item -LiteralPath $view).LastWriteTimeUtc) { throw "$view is older than $s" }
    }
}
$payload = Join-Path $here 'build\payload'
if (-not (Test-Path -LiteralPath (Join-Path $payload 'resources.pri'))) { throw "no $payload\resources.pri (package.ps1 -Execute makes it)" }
try {
    foreach ($arch in 'x64', 'x86') {
        New-Item -ItemType Directory -Path "$stage\u1_0\$arch", "$stage\u1_1\$arch" | Out-Null
        Copy-Item -LiteralPath (Join-Path $u10 "build\$arch\launcher.exe") -Destination "$stage\u1_0\$arch"
        Copy-Item -LiteralPath (Join-Path $here "build\$arch\view.exe") -Destination "$stage\u1_1\$arch"
    }
    Copy-Item -LiteralPath $payload -Destination "$stage\u1_1\payload" -Recurse
    $sums = Get-ChildItem -LiteralPath $stage -Recurse -File | Sort-Object FullName | ForEach-Object {
        $rel = $_.FullName.Substring($stage.Length + 1).Replace('\', '/')
        "$((Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant())  $rel"
    }
    [IO.File]::WriteAllText("$stage\SHA256SUMS", ($sums -join "`n") + "`n")
    $src = @('view.cpp', 'plm.cpp', 'launcher.cpp' | ForEach-Object { "$(Get-LfSha256 $sources[$_])  $_" })
    # the files resources.pri is made from: a changed resource needs a new payload
    $src += Get-ChildItem -LiteralPath (Join-Path $here 'resources') -Recurse -File | Sort-Object FullName | ForEach-Object {
        "$(Get-LfSha256 $_.FullName)  " + $_.FullName.Substring($here.Length + 1).Replace('\', '/')
    }
    [IO.File]::WriteAllText("$stage\SOURCES.sha256", ($src -join "`n") + "`n")
    $out = [IO.Path]::GetFullPath($OutTar)
    & tar.exe -cf $out -C $stage .
    if ($LASTEXITCODE -ne 0) { throw "tar failed ($LASTEXITCODE)" }
    "$out $((Get-Item -LiteralPath $out).Length) bytes, sha256 $((Get-FileHash -LiteralPath $out -Algorithm SHA256).Hash.ToLowerInvariant())"
    $src
} finally {
    if (Test-Path -LiteralPath $stage) { [IO.Directory]::Delete($stage, $true) }
}
