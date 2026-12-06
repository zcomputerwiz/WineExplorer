@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Copyright 2026 WineExplorer contributors
rem build.cmd ARCH [OUTDIR]: appsvc.exe (an AppContainer application) and companion.exe (full trust) with MSVC;
rem default output build\ARCH next to this script
setlocal
set SRC=%~dp0
set OUT=%~2
if "%OUT%"=="" set OUT=%SRC%build\%1
set SDK=C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0\cppwinrt
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" %1 10.0.26100.0 >nul 2>&1
if not exist "%OUT%" mkdir "%OUT%"
cd /d "%OUT%" || exit /b 1
cl /nologo /std:c++17 /EHsc /MT /W3 /I"%SDK%" "%SRC%appsvc.cpp" /link /APPCONTAINER /OUT:appsvc.exe runtimeobject.lib windowsapp.lib ole32.lib || exit /b 1
cl /nologo /std:c++17 /EHsc /MT /W3 /I"%SDK%" "%SRC%companion.cpp" /link /OUT:companion.exe runtimeobject.lib windowsapp.lib ole32.lib || exit /b 1
echo BUILD-OK %1
