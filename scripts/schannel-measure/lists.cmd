@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Copyright 2026 WineExplorer contributors
rem lists.cmd: the second question, with an issuer of its own of which no list was ever read: puts it into the
rem machine's store, measures, and takes it out again. Start it from an administrator's command prompt, 5 minutes.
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
certutil -f -addstore Root root2.cer > results\store.txt
if errorlevel 1 (
  type results\store.txt
  exit /b 1
)
echo Measuring, 64 bit
tr64.exe lists > results\lists64.txt 2>&1
echo Measuring, 32 bit
tr32.exe lists > results\lists32.txt 2>&1
call remove.cmd
