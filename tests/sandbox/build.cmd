@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Copyright 2026 WineExplorer contributors
rem containment.c for both widths with Visual Studio's build tools; only compiles
setlocal
set VC=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build
cd /d %~dp0
for %%a in (64 32) do (
  setlocal
  call "%VC%\vcvars%%a.bat" >nul 2>nul
  cl /nologo /std:c11 /MT /O1 /W3 /D_CRT_SECURE_NO_WARNINGS containment.c /Fe:containment%%a.exe /Fo:containment%%a.obj /link /manifest:embed /manifestuac:"level='asInvoker' uiAccess='false'" /subsystem:console /delayload:user32.dll /delayload:gdi32.dll /delayload:shell32.dll /delayload:ole32.dll
  endlocal
)
