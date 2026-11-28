@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0"
title Wylyn3D - Assistant R16.5.1

echo ========================================================
echo Wylyn3D R16.5.1 - Assistant guide - C5.1 (CANDIDAT PRIVE)
echo ========================================================
echo Aucune installation ou suppression automatique.
echo Bitdefender et la protection Windows restent actifs.
echo.
if not exist "VERIFIER-R16.ps1" goto :missing
if not exist "Wylyn3D-Setup-R16.ps1" goto :missing
if not exist "R16-SHA256SUMS.txt" goto :missing
powershell.exe -NoLogo -NoProfile -File "%~dp0VERIFIER-R16.ps1"
if errorlevel 1 goto :stop
powershell.exe -STA -NoLogo -NoProfile -File "%~dp0Wylyn3D-Setup-R16.ps1"
if errorlevel 1 goto :stop
exit /b 0
:missing
echo STOP : Fichiers R16 absents, aucune action.
pause
exit /b 3
:stop
echo.
echo STOP : Controle, execution PowerShell ou securite Windows a refuse l'action.
echo NE PAS desactiver Bitdefender ni relancer une action unique apres erreur.
pause
exit /b 2
