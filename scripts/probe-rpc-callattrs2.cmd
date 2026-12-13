@echo off
rem Build probe-rpc-callattrs2.exe: probe-rpc-callattrs2.cmd <x64|x86> <outdir>
if "%1"=="x86" (set ENVARCH=win32) else (set ENVARCH=%1)
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" %1 >nul 2>&1
cd /d %~dp0
midl /nologo /prefix server sv_ /env %ENVARCH% /h %2\probe-rpc-callattrs2_h.h /c_ext /ms_ext /app_config /out %2 probe-rpc-callattrs2.idl
if errorlevel 1 exit /b 1
cl /nologo /W3 /I%2 /DUNICODE /D_UNICODE probe-rpc-callattrs2.c %2\probe-rpc-callattrs2_s.c %2\probe-rpc-callattrs2_c.c /Fe:%2\probe-rpc-callattrs2.exe /Fo:%2\ /link rpcrt4.lib
