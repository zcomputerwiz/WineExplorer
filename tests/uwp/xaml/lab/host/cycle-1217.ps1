# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# BXAML-29 loop: commit the Uno.UI patch (message file), build it into the cache, pin it, build both shim zips with
# self-tests, copy them to xamlshim-itt-*, then the tile pictures (-Tiles N) and/or the big sessions (-Big N)
param([string]$Message, [int]$Tiles, [int]$Big)
$i='D:\WSL\g4b2-xfer\items'; $u='D:\DeepThought\uno-765'; $s='C:\Users\Owner\AppData\Local\Temp\claude\f10dd599a76cdd8a\cc6dd05f-7e73-49f2-be6b-aa4119777252\scratchpad'
& { $ErrorActionPreference='Continue'
if ($Message) {
  git -C $u add -A WINEEXPLORER-CHANGES.md src/Uno.UI
  git -C $u commit -q -F $Message 2>&1 | Out-Null
  git -C $u push -q origin HEAD 2>&1 | Out-Null
}
$h=(git -C $u rev-parse HEAD).Trim(); "patch $h"
$pin='D:\DeepThought\uno-xbg\wex\packaging\uno-ui.pin.props'
if (-not (Test-Path "D:\WSL\wex-iso\component-cache\uno-ui\$h\Uno.UI.dll")) {
  & D:\WSL\tools\pwsh7\7.7.1\pwsh.exe -NoProfile -File D:\DeepThought\uno-xbg\wex\packaging\build-uno-ui.ps1 -Commit $h *> "$i\build-uno-ui-last.log"
}
if (-not (Test-Path "D:\WSL\wex-iso\component-cache\uno-ui\$h\Uno.UI.dll")) { 'Uno.UI build failed'; Get-Content "$i\build-uno-ui-last.log" | Select-String 'error' | Select-Object -First 8 | ForEach-Object Line; return }
$sha=(Get-FileHash "D:\WSL\wex-iso\component-cache\uno-ui\$h\Uno.UI.dll").Hash.ToLower(); "sha $sha"
$old=([xml](Get-Content -Raw $pin)).Project.PropertyGroup.WexUnoUiCommit
$t=[IO.File]::ReadAllText($pin) -replace '<WexUnoUiCommit>[0-9a-f]+<', "<WexUnoUiCommit>$h<" -replace '<WexUnoUiSha256>[0-9a-f]+<', "<WexUnoUiSha256>$sha<"
[IO.File]::WriteAllText($pin,$t)
if ($old -ne $h -and (Test-Path "D:\WSL\wex-iso\component-cache\uno-ui\$old")) { Remove-Item -Recurse -Force "D:\WSL\wex-iso\component-cache\uno-ui\$old" }
& "$i\mark-1217.ps1" -Both *> "$i\mark-last.log"
foreach ($f in 'selftest-acc.txt','selftest-x86.txt') { "$f $((Get-Item "$s\$f").LastWriteTime): $(Get-Content "$s\$f" | Select-Object -Last 1)"; Get-Content "$s\$f" | Select-String 'FAIL' | ForEach-Object Line }
Add-Type -AssemblyName System.IO.Compression.FileSystem
foreach ($a in 'x64','x86') {
  $zp="D:\WSL\g4b2-xfer\xamlshim-it-win-$a.zip"; $z=[IO.Compression.ZipFile]::OpenRead($zp); $e=$z.Entries | Where-Object FullName -eq 'XamlShim/Uno.UI.dll'
  $ms=New-Object IO.MemoryStream; $st=$e.Open(); $st.CopyTo($ms); $st.Dispose(); $z.Dispose()
  $zh=[BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($ms.ToArray())).Replace('-','').ToLower()
  "$a zip $((Get-Item $zp).LastWriteTime) pinned dll: $($zh -eq $sha)"
  Copy-Item $zp "D:\WSL\g4b2-xfer\xamlshim-itt-win-$a.zip" -Force
}
if ($Tiles) { & "$i\tilelin-1217.ps1" -n $Tiles -Zip itt *> "$i\tiles-last.log"; Get-Content "$i\tiles-last.log" | Select-Object -Last 40 }
if ($Big) { & "$i\bigrun-1217.ps1" -n $Big -Zip itt *> "$i\big-last.log"; Get-Content "$i\big-last.log" | Where-Object { $_ -match '^###|^big\w* |^shim ok|^RUN INVALID' -and $_ -notmatch 'last line' } }
}
exit 0
