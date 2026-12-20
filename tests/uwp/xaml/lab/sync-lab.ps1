# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# The XAML lab scripts that decide whether a run counts (README.md): their working copies live outside the repository
# (D:\WSL\g4b2-xfer and the agent's scratch folder), where the runs use them; this folder holds the reviewed copies.
#   sync-lab.ps1          copy each working copy here (then review the diff and commit)
#   sync-lab.ps1 -Check   compare only; exit 1 when a working copy differs from this folder or is missing
#   sync-lab.ps1 -Restore copy this folder's files to the working locations (a new machine, a cleared scratch folder)
param([switch]$Check, [switch]$Restore, [string]$Scratch = $env:WEX_LAB_SCRATCH)
$ErrorActionPreference = 'Stop'
if (-not $Scratch) { $Scratch = 'C:\Users\Owner\AppData\Local\Temp\claude\f10dd599a76cdd8a\cc6dd05f-7e73-49f2-be6b-aa4119777252\scratchpad' }
$x = 'D:\WSL\g4b2-xfer'
# file in this folder = working copy
$map = [ordered]@{
    'host/u1push.ps1'            = "$x\u1push.ps1"
    'host/u1run.ps1'             = "$x\u1run.ps1"
    'host/cycle-1217.ps1'        = "$x\items\cycle-1217.ps1"
    'host/bigrun-1217.ps1'       = "$x\items\bigrun-1217.ps1"
    'host/itrun-big-1217.ps1'    = "$x\items\itrun-big-1217.ps1"
    'host/itrun-diag-1217.ps1'   = "$x\items\itrun-diag-1217.ps1"
    'host/itrun-diag75-1217.ps1' = "$x\items\itrun-diag75-1217.ps1"
    'host/check-shim-1217.ps1'   = "$x\items\check-shim-1217.ps1"
    'host/mark-1217.ps1'         = "$x\items\mark-1217.ps1"
    'host/gp-np.ps1'             = "$x\items\gp-np.ps1"
    'host/build-np.ps1'          = "$x\items\build-np.ps1"
    'host/acc-build.ps1'         = "$Scratch\acc-build.ps1"
    'host/shim-quick-cp.ps1'     = "$Scratch\shim-quick-cp.ps1"
    'host/quick-pack.py'         = "$Scratch\quick-pack.py"
    'host/icu86.py'              = "$Scratch\icu86.py"
    'host/tb_zip.py'             = "$Scratch\tb_zip.py"
    'guest/fs-guest.sh'          = "$x\fs-guest.sh"
    'guest/tb-wmstart.sh'        = "$x\tb-wmstart.sh"
    'guest/wsk-1217.sh'          = "$x\wsk-1217.sh"
    'guest/mrck.sh'              = "$x\mrck.sh"
    'guest/e2e-component.py'     = "$Scratch\e2e-component.py"
}
$bad = 0
foreach ($k in $map.Keys) {
    $here = Join-Path $PSScriptRoot $k
    $work = $map[$k]
    if ($Restore) {
        New-Item -ItemType Directory -Force -Path (Split-Path $work) | Out-Null
        Copy-Item -LiteralPath $here -Destination $work -Force; "restored $work"; continue
    }
    if (-not (Test-Path -LiteralPath $work)) { "MISSING  $work"; $bad++; continue }
    $same = (Test-Path -LiteralPath $here) -and ((Get-FileHash -LiteralPath $here).Hash -eq (Get-FileHash -LiteralPath $work).Hash)
    if ($same) { continue }
    if ($Check) { "DIFFERS  $k  ($work)"; $bad++; continue }
    New-Item -ItemType Directory -Force -Path (Split-Path $here) | Out-Null
    Copy-Item -LiteralPath $work -Destination $here -Force; "copied   $k"
}
if ($Check) { if ($bad) { "$bad of $($map.Count) differ or are missing"; exit 1 } else { "all $($map.Count) the same" } }
