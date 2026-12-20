# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# the test XamlShim of D:\DeepThought\uno-xbg for both widths, self-tested, packed as xamlshim-it-win-*.zip in
# D:\WSL\g4b2-xfer (build outputs in WEX_LAB_SCRATCH, lab-common-1217.ps1). The Uno.UI.dll comes from WEX_UNO_UI_CACHE
# when set (the cycle sets the lab's cache).
. "$PSScriptRoot\lab-common-1217.ps1"
$env:PATH = "$env:LOCALAPPDATA\Microsoft\dotnet;$env:PATH"
if (Test-LabInRepo $LabScratch) { throw "the scratch folder $LabScratch is inside a git repository" }
& "$PSScriptRoot\acc-build.ps1" | Select-String 'rc|exit|failed|FAIL|error' | ForEach-Object Line
$out86 = "$LabScratch\quickpub-x86\XamlShim"
dotnet publish D:\DeepThought\uno-xbg\wex\XamlShim -c Release -f net10.0-desktop -r win-x86 --self-contained -o $out86 -nologo -v q | Select-String ': error '
"x86 publish rc $LASTEXITCODE"
python "$PSScriptRoot\icu86.py" $out86
$p = Start-Process "$out86\XamlShim.exe" -ArgumentList '--classes', "`"$out86\classes.txt`"" -Wait -PassThru -NoNewWindow; "classes rc $($p.ExitCode)"
$p = Start-Process "$out86\XamlShim.exe" -ArgumentList '--selftest', "`"$LabScratch\selftest-x86.txt`"" -Wait -PassThru -NoNewWindow; "x86 selftest rc $($p.ExitCode)"
# the base archives are read only here (component-cache is frozen): the copies from the last release
python "$PSScriptRoot\tb_zip.py" $out86 "$LabX\xamlshim-tb-win-x86.zip" "$LabX\xamlshim-it-win-x86.zip"
python "$PSScriptRoot\tb_zip.py" "$LabScratch\quickpub-cp\XamlShim" "$LabX\xamlshim-tb-win-x64.zip" "$LabX\xamlshim-it-win-x64.zip"
Get-ChildItem "$LabX\xamlshim-it-win-*.zip" | ForEach-Object { "$($_.Name) $($_.Length)" }
