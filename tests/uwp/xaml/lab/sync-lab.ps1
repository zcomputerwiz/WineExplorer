# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# The XAML lab scripts that decide whether a run counts (README.md): their working copies live in D:\WSL\g4b2-xfer,
# where the runs use them; this folder holds the reviewed copies.
#   sync-lab.ps1          copy each working copy here (then review the diff and commit)
#   sync-lab.ps1 -Check   compare only; exit 1 when a working copy differs from this folder or is missing
#   sync-lab.ps1 -Restore copy this folder's files to the working locations (a new machine)
# The comparison ignores CR, since a checkout gives .ps1 files CRLF (.gitattributes) and the working copies are LF.
param([switch]$Check, [switch]$Restore)
$ErrorActionPreference = 'Stop'
$x = 'D:\WSL\g4b2-xfer'
# file in this folder = working copy
$map = [ordered]@{
    'host/lab-common-1217.ps1'   = "$x\items\lab-common-1217.ps1"
    'host/u1push.ps1'            = "$x\u1push.ps1"
    'host/u1run.ps1'             = "$x\u1run.ps1"
    'host/cycle-1217.ps1'        = "$x\items\cycle-1217.ps1"
    'host/bigrun-1217.ps1'       = "$x\items\bigrun-1217.ps1"
    'host/itrun-big-1217.ps1'    = "$x\items\itrun-big-1217.ps1"
    'host/check-shim-1217.ps1'   = "$x\items\check-shim-1217.ps1"
    'host/mark-1217.ps1'         = "$x\items\mark-1217.ps1"
    'host/build-np.ps1'          = "$x\items\build-np.ps1"
    'host/acc-build.ps1'         = "$x\items\acc-build.ps1"
    'host/shim-quick-cp.ps1'     = "$x\items\shim-quick-cp.ps1"
    'host/quick-pack.py'         = "$x\items\quick-pack.py"
    'host/icu86.py'              = "$x\items\icu86.py"
    'host/tb_zip.py'             = "$x\items\tb_zip.py"
    'guest/fs-guest.sh'          = "$x\fs-guest.sh"
    'guest/tb-wmstart.sh'        = "$x\tb-wmstart.sh"
    'guest/wsk-1217.sh'          = "$x\wsk-1217.sh"
    'guest/e2e-component.py'     = "$x\e2e-component.py"
    'guest/lab-wm.c'             = "$x\lab-wm.c"
    'windows/winrec-1217.ps1'    = "$x\items\winrec-1217.ps1"
    'windows/winrec-guest.ps1'   = "$x\items\winrec-guest.ps1"
}
function Read-NoCr([string]$p) { [IO.File]::ReadAllText($p).Replace("`r", '') }
$bad = 0
foreach ($k in $map.Keys) {
    $here = Join-Path $PSScriptRoot $k
    $work = $map[$k]
    if ($Restore) {
        New-Item -ItemType Directory -Force -Path (Split-Path $work) | Out-Null
        [IO.File]::WriteAllText($work, (Read-NoCr $here)); "restored $work"; continue
    }
    if (-not (Test-Path -LiteralPath $work)) { "MISSING  $work"; $bad++; continue }
    $same = (Test-Path -LiteralPath $here) -and ((Read-NoCr $here) -ceq (Read-NoCr $work))
    if ($same) { continue }
    if ($Check) { "DIFFERS  $k  ($work)"; $bad++; continue }
    New-Item -ItemType Directory -Force -Path (Split-Path $here) | Out-Null
    Copy-Item -LiteralPath $work -Destination $here -Force; "copied   $k"
}
if ($Check) { if ($bad) { "$bad of $($map.Count) differ or are missing"; exit 1 } else { "all $($map.Count) the same" } }
