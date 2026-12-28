@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Copyright 2026 WineExplorer contributors
rem remove.cmd: takes the test issuer out of the machine's store. run.cmd calls it at the end;
rem start it by hand (as administrator) when run.cmd was stopped before its end.
cd /d "%~dp0"
echo Removing the test issuer
if not exist results mkdir results
certutil -delstore Root 3FF37F8D191BCEBC0F176795D17EB58996325CB4 >> results\store.txt
certutil -store Root 3FF37F8D191BCEBC0F176795D17EB58996325CB4 >nul 2>&1
if errorlevel 1 (echo The test issuer is gone.) else (echo THE TEST ISSUER IS STILL THERE, please run remove.cmd as administrator.)
