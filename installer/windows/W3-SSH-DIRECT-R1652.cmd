@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Wylyn3D R16.5 - Direct OpenSSH runner, no PowerShell child, no encoded commands.
rem Arguments: ACTION USER SERVER_IP [REPORT or STATION_IP]
set "ACTION=%~1"
set "USER=%~2"
set "SERVER=%~3"
set "EXTRA=%~4"
if "%USER%"=="" goto :usage
if "%SERVER%"=="" goto :usage
where ssh.exe >nul 2>nul
if errorlevel 1 goto :no_ssh
set "DEST=%USER%@%SERVER%"
if /I "%ACTION%"=="CHECK" goto :check
if /I "%ACTION%"=="INSTALL" goto :install
if /I "%ACTION%"=="TUNNEL" goto :tunnel
if /I "%ACTION%"=="PRINTER" goto :printer
if /I "%ACTION%"=="KEY" goto :key
if /I "%ACTION%"=="STATION" goto :station
goto :usage

:check
if "%EXTRA%"=="" goto :usage
echo Wylyn3D - verification SSH en lecture seule.
echo Saisir le mot de passe SSH et verifier l'empreinte si demande.
ssh.exe -o PubkeyAuthentication=no -o PreferredAuthentications=password,keyboard-interactive -o StrictHostKeyChecking=ask -o ConnectTimeout=7 -o ConnectionAttempts=1 -o NumberOfPasswordPrompts=3 -T "%DEST%" "printf W3_OS=; uname -s; printf W3_ARCH=; uname -m; printf W3_PY=; python3 --version 2>&1; printf W3_DOCKER=; if docker info >/dev/null 2>&1; then echo USER_OK; elif sudo -n docker info >/dev/null 2>&1; then echo SUDO_OK; else echo UNAVAILABLE; fi; printf W3_COMPOSE=; docker compose version 2>/dev/null || sudo -n docker compose version 2>/dev/null || echo UNAVAILABLE; if test -e $HOME/wylyn3d-installation; then echo W3_RUNTIME=PRESENT; if test -f $HOME/w3_c5_onboarding.py && sha256sum $HOME/w3_c5_onboarding.py | grep -q ^67442074ed63f8b1f12396c401c678cd322fba04048bde670da729713d9c2341; then python3 -B $HOME/w3_c5_onboarding.py status; else echo W3_SETUP=STOP_UNVERIFIED; fi; else echo W3_RUNTIME=ABSENT; if test -e $HOME/WYLYN3D-C5-SANS-IP-STATION-CANDIDAT; then echo W3_SETUP=STOP_PARTIAL; else echo W3_SETUP=NEW; fi; fi" > "%EXTRA%.tmp"
set "RC=%ERRORLEVEL%"
>> "%EXTRA%.tmp" echo W3_SSH_RC=%RC%
move /Y "%EXTRA%.tmp" "%EXTRA%" >nul
if errorlevel 1 goto :report_fail
type "%EXTRA%"
echo.
if not "%RC%"=="0" echo STOP: verification SSH code %RC%.
echo Fin de verification. Revenir a l'assistant.
pause
exit /b %RC%

:install
where scp.exe >nul 2>nul
if errorlevel 1 goto :no_scp
if not exist "%~dp0payload\C5_SOURCE.zip" goto :no_pkg
if not exist "%~dp0payload\r10_server_first_install.sh" goto :no_pkg
if not exist "%~dp0payload\w3_c5_onboarding.py" goto :no_pkg
echo ================================================================
echo Wylyn3D - INSTALLATION SERVEUR C5.1 (UNE SEULE EXECUTION)
echo ================================================================
echo Transfert des 3 fichiers via SCP, puis installation interactive.
echo Ne jamais relancer apres un echec d'installation sans diagnostic.
scp.exe -O -o PubkeyAuthentication=no -o PreferredAuthentications=password,keyboard-interactive -o StrictHostKeyChecking=ask -o ConnectTimeout=10 -o NumberOfPasswordPrompts=3 "%~dp0payload\C5_SOURCE.zip" "%~dp0payload\r10_server_first_install.sh" "%~dp0payload\w3_c5_onboarding.py" "%DEST%:"
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" goto :fail
ssh.exe -o PubkeyAuthentication=no -o PreferredAuthentications=password,keyboard-interactive -tt -o StrictHostKeyChecking=ask -o ConnectTimeout=10 -o NumberOfPasswordPrompts=3 "%DEST%" "bash ./r10_server_first_install.sh %SERVER% 1fbbf036b50f4cb7b9907cebb19a70eea4bcabee1528be6342912d61f15c1728"
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" goto :fail
echo W3_INSTALL_COMMAND_OK - Verifier le statut C5 avant l'etape suivante.
pause
exit /b 0

:tunnel
echo Bambuddy via tunnel SSH local: http://127.0.0.1:19445/
echo Laisser cette fenetre ouverte. CTRL+C pour quitter.
ssh.exe -o PubkeyAuthentication=no -o PreferredAuthentications=password,keyboard-interactive -o StrictHostKeyChecking=ask -o ExitOnForwardFailure=yes -o ConnectTimeout=10 -o ServerAliveInterval=30 -N -L 127.0.0.1:19445:127.0.0.1:19444 "%DEST%"
set "RC=%ERRORLEVEL%"
echo Tunnel SSH termine, code %RC%.
pause
exit /b %RC%

:printer
echo ASSOCIATION P1S : operation de configuration executee UNE SEULE FOIS.
echo 1/2 - A l'invite SSH password: saisir le MOT DE PASSE du compte DEBIAN.
echo       Ce n'est pas le mot ASSOCIER.
echo 2/2 - APRES la connexion, saisir ASSOCIER a la demande du programme.
ssh.exe -o PubkeyAuthentication=no -o PreferredAuthentications=password,keyboard-interactive -tt -o StrictHostKeyChecking=ask -o ConnectTimeout=10 "%DEST%" "sha256sum $HOME/w3_c5_onboarding.py | grep -q ^67442074ed63f8b1f12396c401c678cd322fba04048bde670da729713d9c2341 && python3 -B $HOME/w3_c5_onboarding.py choose-printer"
goto :after_action

:key
echo LIAISON CLE API BAMBUDDY : DEUX SAISIES, PAS DE MOT LIER.
echo 1/2 - A l'invite SSH password:, saisir le MOT DE PASSE du compte DEBIAN.
echo       NE PAS COLLER la cle API a cette invite SSH.
echo 2/2 - Attendre le texte "Cle API Bambuddy bb_... (masquee) :".
echo       COLLER UNIQUEMENT ICI la nouvelle cle API, puis ENTREE.
echo       Aucun caractere n'apparaitra a l'ecran pendant cette saisie.
echo       Ne pas saisir LIER : l'accord a deja ete confirme dans l'assistant.
echo Le serveur refuse automatiquement une seconde liaison de cle.
ssh.exe -o PubkeyAuthentication=no -o PreferredAuthentications=password,keyboard-interactive -tt -o StrictHostKeyChecking=ask -o ConnectTimeout=10 "%DEST%" "sha256sum $HOME/w3_c5_onboarding.py | grep -q ^67442074ed63f8b1f12396c401c678cd322fba04048bde670da729713d9c2341 && python3 -B $HOME/w3_c5_onboarding.py status | grep -qx W3_SETUP=READY_KEY && python3 -B $HOME/WYLYN3D-C5-SANS-IP-STATION-CANDIDAT/install.py verify && python3 -B $HOME/WYLYN3D-C5-SANS-IP-STATION-CANDIDAT/install.py link-bambuddy-key --runtime $HOME/wylyn3d-installation --confirm-first-key"
goto :after_action

:station
if "%EXTRA%"=="" goto :usage
echo AUTORISATION IP STATION %EXTRA% : a executer UNE SEULE FOIS.
echo 1/2 - SSH demande password: saisir le MOT DE PASSE du compte DEBIAN.
echo 2/2 - APRES la connexion, saisir AUTORISER a la demande du programme.
ssh.exe -o PubkeyAuthentication=no -o PreferredAuthentications=password,keyboard-interactive -tt -o StrictHostKeyChecking=ask -o ConnectTimeout=10 "%DEST%" "sha256sum $HOME/w3_c5_onboarding.py | grep -q ^67442074ed63f8b1f12396c401c678cd322fba04048bde670da729713d9c2341 && python3 -B $HOME/w3_c5_onboarding.py authorize-station --ip %EXTRA%"
goto :after_action

:after_action
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" goto :fail
echo Action terminee, code 0. Dans l'assistant, cliquer Verifier avant autre action.
pause
exit /b 0

:report_fail
echo STOP : impossible d'ecrire le rapport SSH de verification.
pause
exit /b 9
:no_ssh
echo STOP : ssh.exe absent.
pause
exit /b 2
:no_scp
echo STOP : scp.exe absent.
pause
exit /b 2
:no_pkg
echo STOP : paquet serveur incomplet.
pause
exit /b 3
:fail
echo STOP code %RC% : conserver les messages. NE PAS RELANCER UNE ACTION UNIQUE.
pause
exit /b %RC%
:usage
echo STOP : arguments inconnus. Ce script est normalement pilote par l'assistant Wylyn3D.
pause
exit /b 4
