#!/usr/bin/env bash
# Wylyn3D R10 C5: fresh server installation with no Station IP.
# Does not flash USB or configure a printer. One shot on first install.
set -Eeuo pipefail
umask 077
fail(){ echo "W3_R10_STOP: $*" >&2; exit 2; }
trap 'rc=$?; echo "W3_R10_STOP: installation interrompue a la ligne $LINENO (code $rc); NE PAS RELANCER." >&2; exit "$rc"' ERR
[ "$#" -eq 2 ] || fail 'Arguments inattendus'
SERVER_IP="$1"
EXPECTED="$2"
[ "$EXPECTED" = '1fbbf036b50f4cb7b9907cebb19a70eea4bcabee1528be6342912d61f15c1728' ] || fail 'Empreinte de paquet inconnue'
[ "$(id -u)" -ne 0 ] || fail 'Exécution root interdite'
command -v python3 >/dev/null || fail 'Python absent'
command -v docker >/dev/null || fail 'Docker absent'
command -v openssl >/dev/null || fail 'OpenSSL absent'
python3 - "$SERVER_IP" <<'PYTHON'
import ipaddress,sys
try:
 a=ipaddress.ip_address(sys.argv[1]);assert a.version==4 and a.is_private and not a.is_loopback and not a.is_link_local
except (AssertionError,ValueError):sys.exit('W3_R10_STOP: IPv4 LAN serveur invalide')
PYTHON
ONBOARD="$HOME/w3_c5_onboarding.py"
[ -f "$ONBOARD" ] && [ ! -L "$ONBOARD" ] || fail 'Assistant de configuration C5 absent'
[ "$(sha256sum "$ONBOARD" | cut -d' ' -f1)" = '67442074ed63f8b1f12396c401c678cd322fba04048bde670da729713d9c2341' ] || fail 'Assistant de configuration C5 modifie'
PKG="$HOME/C5_SOURCE.zip"
SOURCE="$HOME/WYLYN3D-C5-SANS-IP-STATION-CANDIDAT"
RUNTIME="$HOME/wylyn3d-installation"
[ -f "$PKG" ] && [ ! -L "$PKG" ] || fail 'Archive absente ou lien symbolique'
[ ! -e "$SOURCE" ] && [ ! -L "$SOURCE" ] || fail 'Dossier C5 existe deja. NE PAS RELANCER'
[ ! -e "$RUNTIME" ] && [ ! -L "$RUNTIME" ] || fail 'Runtime existe deja. NE PAS RELANCER'
sha256sum --check --status <<< "$EXPECTED  $PKG" || fail 'SHA-256 archive incorrect'
python3 - "$PKG" "$HOME" <<'PYTHON'
from pathlib import Path
import sys,zipfile,stat
src=Path(sys.argv[1]);dst=Path(sys.argv[2]);root='WYLYN3D-C5-SANS-IP-STATION-CANDIDAT/'
with zipfile.ZipFile(src) as z:
 members=z.infolist()
 if len(members)<70:sys.exit('W3_R10_STOP: archive incomplete')
 for i in members:
  name=i.filename
  if not name.startswith(root) or '..' in name.split('/') or name.startswith('/'):
   sys.exit('W3_R10_STOP: chemin archive incorrect')
  mode=i.external_attr>>16
  if stat.S_ISLNK(mode):sys.exit('W3_R10_STOP: lien symbolique interdit')
 if z.testzip() is not None:sys.exit('W3_R10_STOP: ZIP endommage')
 z.extractall(dst)
PYTHON
cd "$SOURCE"
python3 -B install.py verify
printf '\n=== PREPARATION : nouveau mot de passe ADMIN WYLYN3D (min. 16) ===\n'
# Terminal interactive by design: password is requested by getpass, never as CLI option.
python3 -B install.py prepare --bind-ip "$SERVER_IP"
python3 -B install.py preflight
printf '\n=== INSTALLATION UNIQUE DES 5 SERVICES C5 ===\n'
python3 -B install.py install --confirm-fresh-installation
printf '\n=== DOCTOR (STATION PENDING: 403 POUR TOUS) ===\n'
python3 -B install.py doctor --json
printf '\nW3_R10_SERVER_READY: 5 services C5 demarres, Station HTTP fermee, IP Station non requise.\n'
printf 'Etapes non realisees : Bambuddy/P1S, cle API, Station, NFC, premier flash.\n'
