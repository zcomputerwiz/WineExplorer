# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Shared by the XAML lab scripts (dot-source it): where things are, and the hashes a run is checked with.
#   WEX_LAB_SCRATCH        the build outputs (shim publishes, self-test results, the base zip); default D:\WSL\g4b2-xfer\lab-scratch
#   WEX_LAB_UNO_UI_CACHE   the lab's own Uno.UI.dll cache (build-uno-ui.ps1 -Cache); default D:\WSL\g4b2-xfer\lab-uno-ui-cache
# The lab never writes to or deletes from the shared component cache, which the ISO and XamlShim release builds read.
$LabX = 'D:\WSL\g4b2-xfer'
$LabItems = Join-Path $LabX 'items'
$LabScratch = if ($env:WEX_LAB_SCRATCH) { $env:WEX_LAB_SCRATCH } else { Join-Path $LabX 'lab-scratch' }
$LabUnoCache = if ($env:WEX_LAB_UNO_UI_CACHE) { $env:WEX_LAB_UNO_UI_CACHE } else { Join-Path $LabX 'lab-uno-ui-cache' }
$SharedUnoCache = 'D:\WSL\wex-iso\component-cache\uno-ui'
if ([IO.Path]::GetFullPath($LabUnoCache).TrimEnd('\') -ieq $SharedUnoCache) {
    throw "WEX_LAB_UNO_UI_CACHE is the shared component cache ($SharedUnoCache): the lab uses a cache of its own"
}

function Test-LabInRepo([string]$Path) {
    # true when Path is inside a git working tree (the lab writes no build output into a repository)
    $d = [IO.Path]::GetFullPath($Path)
    while ($d) {
        if (Test-Path -LiteralPath (Join-Path $d '.git')) { return $true }
        $d = Split-Path -Parent $d
    }
    $false
}

function Get-LabSha256([string]$Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Get-LabZipEntrySha256([string]$Zip, [string]$Entry = 'XamlShim/Uno.UI.dll') {
    # the SHA-256 of one file in a zip, or $null when the zip has no such file
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead($Zip)
    try {
        $e = $z.Entries | Where-Object FullName -eq $Entry | Select-Object -First 1
        if (-not $e) { return $null }
        $st = $e.Open()
        try {
            $sha = [Security.Cryptography.SHA256]::Create()
            [BitConverter]::ToString($sha.ComputeHash($st)).Replace('-', '').ToLowerInvariant()
        } finally { $st.Dispose() }
    } finally { $z.Dispose() }
}
