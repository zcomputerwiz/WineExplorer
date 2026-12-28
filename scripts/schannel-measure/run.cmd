@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Copyright 2026 WineExplorer contributors
rem run.cmd: puts the test issuer into the machine's store, measures, and takes the issuer out again.
rem Start it from an administrator's command prompt. It takes up to 10 minutes. Results: results\*.txt
setlocal
cd /d "%~dp0"
fsutil dirty query %systemdrive% >nul 2>&1
if errorlevel 1 (
  echo Please start this from an administrator's command prompt.
  exit /b 1
)
if not exist results mkdir results
ver > results\version.txt
echo Adding the test issuer
certutil -f -addstore Root root.cer > results\store.txt
if errorlevel 1 (
  type results\store.txt
  exit /b 1
)
echo Measuring, 64 bit
tr64.exe memory > results\tr64.txt 2>&1
echo Measuring, 32 bit
tr32.exe > results\tr32.txt 2>&1
call remove.cmd
