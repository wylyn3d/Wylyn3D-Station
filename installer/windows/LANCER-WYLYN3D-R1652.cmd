@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0"
title Wylyn3D Station - R16.5.2 - installation neuve
echo =========================================================
echo Wylyn3D R16.5.2 - Assistant GUI - VERSION CANDIDATE PRIVEE
echo =========================================================
echo Verification de l'installateur original et du module LAN.
echo.
if not exist "R1652-SHA256SUMS.txt" goto :missing
if not exist "VERIFIER-R1652.ps1" goto :missing
if not exist "Wylyn3D-Setup-R1652.ps1" goto :missing
powershell.exe -NoProfile -NoLogo -File "%~dp0VERIFIER-R1652.ps1"
if errorlevel 1 goto :stop
powershell.exe -STA -NoProfile -NoLogo -File "%~dp0Wylyn3D-Setup-R1652.ps1"
if errorlevel 1 goto :stop
exit /b 0
:missing
echo STOP : paquet R16.5.2 incomplet.
pause
exit /b 3
:stop
echo STOP : verification ou execution refusee. Ne pas forcer une reinstall.
pause
exit /b 2
