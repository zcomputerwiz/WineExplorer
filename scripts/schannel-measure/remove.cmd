@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Copyright 2026 WineExplorer contributors
rem remove.cmd: takes the test issuers out of the machine's store. run.cmd and lists.cmd call it at the end;
rem start it by hand (as administrator) when one of them was stopped before its end.
cd /d "%~dp0"
echo Removing the test issuers
if not exist results mkdir results
certutil -delstore Root 3FF37F8D191BCEBC0F176795D17EB58996325CB4 >> results\store.txt 2>&1
certutil -delstore Root 7CDE19A518DDEEBBA14A68DDE3492E897F33A007 >> results\store.txt 2>&1
rem looks for their name in the whole list: what certutil returns for one that is missing is not the same everywhere
certutil -store Root > results\left.txt 2>&1
findstr /c:"wex measuring issuer" results\left.txt >nul
if errorlevel 1 (echo The test issuers are gone.) else (echo A TEST ISSUER IS STILL THERE, please run remove.cmd as administrator.)
del results\left.txt
