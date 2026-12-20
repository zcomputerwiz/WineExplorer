# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# The lab cycle for an Uno.UI patch (D:\DeepThought\uno-765 HEAD): commit it (-Message FILE), build it into the lab's
# own cache (build-uno-ui.ps1, two cold builds), pin it in the shim's working copy for the duration, build both shim
# zips with their self-tests (build-np.ps1), check them, copy them to xamlshim-itt-*, then the probe's list sessions on
# the U1 guest (-Big N: bigrun-1217.ps1, run names tbrN on). The cycle stops before any run unless both zips were
# written by this cycle, hold the Uno.UI.dll it built, and passed their self-tests; the runs are checked against that
# hash. The shim's pin (uno-ui.pin.props) is put back at the end. Nothing is deleted from any cache.
param([string]$Message, [int]$Big)
. 'D:\WSL\g4b2-xfer\items\lab-common-1217.ps1'
$u = 'D:\DeepThought\uno-765'
$pin = 'D:\DeepThought\uno-xbg\wex\packaging\uno-ui.pin.props'
$pinText = [IO.File]::ReadAllText($pin)
$start = Get-Date
& { $ErrorActionPreference = 'Continue'
try {
    if ($Message) {
        git -C $u add -A WINEEXPLORER-CHANGES.md src/Uno.UI
        git -C $u commit -q -F $Message 2>&1 | ForEach-Object { "$_" }
        if ($LASTEXITCODE -ne 0) { "CYCLE STOPPED: git commit in $u failed (exit $LASTEXITCODE)"; return }
        git -C $u push -q origin HEAD 2>&1 | ForEach-Object { "$_" }
        if ($LASTEXITCODE -ne 0) { "CYCLE STOPPED: git push from $u failed (exit $LASTEXITCODE)"; return }
    }
    $h = (git -C $u rev-parse HEAD).Trim(); "patch $h"
    $dir = Join-Path $LabUnoCache $h
    $info = Join-Path $dir 'build.txt'
    if (-not ((Test-Path -LiteralPath $info) -and (Select-String -LiteralPath $info -Pattern '^reproduced \d+ builds' -Quiet))) {
        & D:\WSL\tools\pwsh7\7.7.1\pwsh.exe -NoProfile -File D:\DeepThought\uno-xbg\wex\packaging\build-uno-ui.ps1 -Commit $h -Cache $LabUnoCache *> "$LabItems\build-uno-ui-last.log"
    }
    if (-not ((Test-Path -LiteralPath $info) -and (Select-String -LiteralPath $info -Pattern '^reproduced \d+ builds' -Quiet))) {
        'CYCLE STOPPED: the Uno.UI build failed or did not reproduce'
        Get-Content "$LabItems\build-uno-ui-last.log" | Select-String 'error|differ' | Select-Object -First 8 | ForEach-Object Line
        return
    }
    $sha = Get-LabSha256 (Join-Path $dir 'Uno.UI.dll'); "sha $sha"
    $t = $pinText -replace '<WexUnoUiCommit>[0-9a-f]+<', "<WexUnoUiCommit>$h<" -replace '<WexUnoUiSha256>[0-9a-f]+<', "<WexUnoUiSha256>$sha<"
    [IO.File]::WriteAllText($pin, $t)
    # the shim build takes the dll from the lab's cache
    $env:WEX_UNO_UI_CACHE = $LabUnoCache
    & "$LabItems\build-np.ps1" *> "$LabItems\build-np-last.log"
    Get-Content "$LabItems\build-np-last.log" | Select-String 'rc |exit |: error |failed' | ForEach-Object Line
    $why = @()
    foreach ($f in 'selftest-acc.txt', 'selftest-x86.txt') {
        $p = Join-Path $LabScratch $f
        if (-not (Test-Path -LiteralPath $p) -or (Get-Item -LiteralPath $p).LastWriteTime -lt $start) { $why += "$f was not written by this cycle"; continue }
        $last = Get-Content -LiteralPath $p | Select-Object -Last 1; "${f}: $last"
        if ($last -notmatch '^\d+ ok, 0 failed$') { $why += "${f}: $last" }
    }
    foreach ($a in 'x64', 'x86') {
        $zp = Join-Path $LabX "xamlshim-it-win-$a.zip"
        if (-not (Test-Path -LiteralPath $zp) -or (Get-Item -LiteralPath $zp).LastWriteTime -lt $start) { $why += "xamlshim-it-win-$a.zip was not written by this cycle"; continue }
        $zh = Get-LabZipEntrySha256 $zp
        "$a zip $((Get-Item -LiteralPath $zp).LastWriteTime) Uno.UI.dll $zh"
        if ($zh -ne $sha) { $why += "xamlshim-it-win-$a.zip has Uno.UI.dll $zh, not the build $sha"; continue }
        Copy-Item -LiteralPath $zp -Destination (Join-Path $LabX "xamlshim-itt-win-$a.zip") -Force
    }
    if ($why) { $why | ForEach-Object { "CYCLE STOPPED: $_" }; return }
    "zips ok: both hold $sha"
    if ($Big) {
        & "$LabItems\bigrun-1217.ps1" -n $Big -Zip itt -Want $sha *> "$LabItems\big-last.log"
        Get-Content "$LabItems\big-last.log" | Where-Object { $_ -match '^###|^big\w* |^shim ok|^RUN INVALID|^runs:' -and $_ -notmatch 'last line' }
    }
} finally {
    [IO.File]::WriteAllText($pin, $pinText)
} }
exit 0
