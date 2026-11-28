#!/usr/bin/env python3
"""Wylyn3D P28J + Bambuddy 1.3.0: fresh install candidate, Linux/amd64.

No migration, no overwrite, no firmware flash. Production qualification pending.
"""
from __future__ import annotations
import argparse
import getpass
import hashlib
import ipaddress
import re
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

VERSION = 'P28J-FRESH-INSTALLER-C5'
STATION_IP_PENDING = 'PENDING'  # No Station IP yet: HTTP ACL denies all
ROOT = Path(__file__).resolve().parent
SOURCES = ROOT/'sources'
RELEASE_MANIFEST = ROOT/'DERIVED-SHA256.json'
PROJECT='wylyn3d'
BAMBUDDY='maziggy/bambuddy@sha256:f69650347010b279c85373fa52f0c9aab3982b5f10704fabbd76d7e46158eef5'
GATEWAY_IMAGE='nginx:1.27-alpine'
DEFAULT_PORT=19443
BAMBUDDY_SETUP_PORT=19444  # loopback only; setup via SSH forwarding
DEFAULT_RUNTIME=Path.home()/'wylyn3d-installation'
RELEASE_MANIFEST_SHA='c3a342b4f717056b4f1df0f87e1391f660745163f99404253cca51cf4f8324ce'
STATION_TEMPLATE_SHA='81702f18341b45764542b30dff2395a2b8653766085a77017347cfe71de64851'
STATION_PORT=19446

class Refus(Exception):pass

def refuse(msg):raise Refus(msg)
def need(cond,msg):
    if not cond:refuse(msg)

def digest(path):return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def clean_path(p):
    p=Path(p).expanduser().absolute()
    need(not p.is_symlink() and '..' not in p.parts,'Chemin non autorisé')
    return p

def package_ok():
    """Detect accidental or unexpected changes in this *unsigned* delivery package."""
    manifest=ROOT/'C5-FILES-SHA256.json'
    need(manifest.is_file() and not manifest.is_symlink(),'Manifeste de livraison C5 absent')
    try:
        hashes=json.loads(manifest.read_text(encoding='utf-8'))['files_sha256']
    except (KeyError,ValueError,TypeError):
        refuse('Manifeste de livraison C5 illisible')
    need(isinstance(hashes,dict) and len(hashes)>=70,'Liste de fichiers C5 incoherente')
    actual=set()
    for parent,dirs,files in os.walk(ROOT,followlinks=False):
        dirs[:]=[name for name in dirs if name!='__pycache__']
        files=[name for name in files if not name.endswith('.pyc')]
        for name in dirs+files:
            path=Path(parent)/name
            need(not path.is_symlink(),'Lien symbolique non autorise dans la livraison')
        for name in files:
            path=Path(parent)/name
            rel=path.relative_to(ROOT).as_posix()
            if rel!='C5-FILES-SHA256.json':actual.add(rel)
    need(actual==set(hashes),'Fichiers de livraison C5 modifies')
    for name,sha in hashes.items():
        need(digest(ROOT/name)==sha,'Fichier de livraison altere : '+name)
    return len(hashes)

def sources_ok():
    need((ROOT/'station-http-template.conf').is_file() and
         digest(ROOT/'station-http-template.conf')==STATION_TEMPLATE_SHA,
         'Template Station altere')
    need(RELEASE_MANIFEST.is_file() and not RELEASE_MANIFEST.is_symlink() and digest(RELEASE_MANIFEST)==RELEASE_MANIFEST_SHA,
         'Manifeste officiel R5 différent')
    data=json.loads(RELEASE_MANIFEST.read_text(encoding='utf-8'))
    hashes=data['files_sha256']
    need(len(hashes)==65,'Nombre de sources R5 inattendu')
    found=set()
    for parent,dirs,files in os.walk(SOURCES,followlinks=False):
        # Les imports de tests peuvent produire des caches Python non distribues.
        dirs[:]=[name for name in dirs if name!='__pycache__']
        files=[name for name in files if not name.endswith('.pyc')]
        for name in dirs+files:
            path=Path(parent)/name
            need(not path.is_symlink(),'Lien symbolique interdit dans les sources')
        for name in files:
            path=Path(parent)/name
            found.add(path.relative_to(SOURCES).as_posix())
    need(found==set(hashes),'Liste des sources altérée')
    for name,expected in hashes.items():
        p=SOURCES/name
        need(p.is_file() and digest(p)==expected,'Source altérée : '+name)
    return hashes

def run(args,*,input_text=None,timeout=90,raise_on_error=True):
    p=subprocess.run(args,text=True,input=input_text,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=timeout)
    if raise_on_error and p.returncode:
        refuse('Commande refusée/échouée : '+str(args[:3])+' (code '+str(p.returncode)+')')
    return p

def docker_base():
    p=run(['docker','info','--format','{{json .}}'],raise_on_error=False,timeout=20)
    if p.returncode==0:return ['docker'],json.loads(p.stdout)
    s=run(['sudo','-n','docker','info','--format','{{json .}}'],raise_on_error=False,timeout=20)
    if s.returncode==0:return ['sudo','-n','docker'],json.loads(s.stdout)
    refuse('Docker indisponible pour ce compte (ou sudo non autorisé).')

def docker_preflight():
    docker,info=docker_base()
    need(info.get('OSType')=='linux' and info.get('Architecture') in ('x86_64','amd64'),
         'Candidat préqualifié pour Linux/amd64 uniquement')
    current=run([*docker,'context','show'],timeout=20).stdout.strip()
    need(current=='default','Docker context distant ou inattendu')
    need(os.environ.get('DOCKER_HOST','') in ('','unix:///var/run/docker.sock'), 'DOCKER_HOST inattendu')
    need(os.environ.get('DOCKER_CONTEXT','') in ('','default'), 'DOCKER_CONTEXT inattendu')
    run([*docker,'compose','version'],timeout=20)
    return docker

def no_existing_project(docker):
    res=run([*docker,'ps','-aq','--filter',f'label=com.docker.compose.project={PROJECT}'],timeout=20)
    need(not res.stdout.strip(),'Conteneur Wylyn3D déjà présent, refus de remplacement')
    net=run([*docker,'network','inspect',PROJECT+'_private'],raise_on_error=False,timeout=20)
    need(net.returncode!=0,'Réseau Wylyn3D préexistant')
    for image in ('wylyn3d-bridge:130-c5','wylyn3d-web:130-c5'):
        old=run([*docker,'image','inspect',image],raise_on_error=False,timeout=20)
        need(old.returncode!=0,'Image Wylyn3D préexistante (refus écrasement) : '+image)
    for v in ('bridge_data','bambuddy_data','bambuddy_logs'):
        p=run([*docker,'volume','inspect',PROJECT+'_'+v],raise_on_error=False,timeout=20)
        need(p.returncode!=0,'Volume Wylyn3D préexistant : '+v)

def local_binding(ip,port,probe_port=True):
    try:addr=ipaddress.ip_address(ip)
    except ValueError:refuse('Adresse de liaison invalide')
    need(addr.version==4 and (addr.is_loopback or addr.is_private) and not addr.is_link_local,
         'Utiliser une IPv4 locale privée ou 127.0.0.1')
    need(1024<=port<=65535,'Port HTTPS hors plage autorisée')
    if not addr.is_loopback:
        out=run(['ip','-j','-4','address','show'],timeout=20)
        ips={i.get('local') for d in json.loads(out.stdout) for i in d.get('addr_info',[]) if i.get('family')=='inet'}
        need(ip in ips,'L’IP choisie n’appartient pas à cette machine')
    if probe_port:
        with socket.socket(socket.AF_INET,socket.SOCK_STREAM) as s:
            try:s.bind((ip,port))
            except OSError:refuse('Le port HTTPS est déjà utilisé / indisponible')
    return str(addr)

def station_address(station_ip,bind_ip):
    """Only a confirmed private IPv4 or the explicit fail-closed PENDING state."""
    if station_ip == STATION_IP_PENDING:
        return STATION_IP_PENDING
    try:
        address=ipaddress.ip_address(station_ip)
    except ValueError:
        refuse('Adresse IPv4 de Station invalide')
    need(address.version==4 and address.is_private and not address.is_loopback
         and not address.is_link_local and not address.is_multicast and not address.is_unspecified,
         'La Station doit avoir une adresse IPv4 LAN privee explicite')
    need(str(address)!=bind_ip,'IP Station identique a l IP serveur : ACL ambigue')
    return str(address)

def station_http_conf(station_ip):
    station_ip=station_address(station_ip,'')
    source=ROOT/'station-http-template.conf'
    need(source.is_file() and not source.is_symlink() and digest(source)==STATION_TEMPLATE_SHA,
         'Template du proxy HTTP de Station modifie')
    template=source.read_text(encoding='utf-8')
    need(template.count('__STATION_IP__')==2 and
         'deny all;' in template and 'proxy_set_header Authorization $http_authorization;' in template,
         'ACL/transport HTTP sources inattendus')
    if station_ip == STATION_IP_PENDING:
        # Never replace the IP placeholder with a made-up IP or open access.
        # Remove the only 'allow' rule; keep nginx's 'deny all' in place.
        need(template.count('    allow __STATION_IP__;')==1,
             'P35 allow-rule impossible to remove safely')
        return template.replace('    allow __STATION_IP__;','    # PENDING: no Station yet; no clients allowed')\
                       .replace('__STATION_IP__','PENDING')
    return template.replace('__STATION_IP__',station_ip)

def public_url(ip,port):return f'https://{ip}:{port}'

def config_for(ip,port,password):
    need(16<=len(password)<=256 and '\n' not in password and '\r' not in password,
         'Mot de passe : 16 à 256 caractères')
    salt=secrets.token_bytes(16)
    password_hash=hashlib.pbkdf2_hmac('sha256',password.encode('utf-8'),salt,600000,32).hex()
    return {
      '_INFORMATION':VERSION,
      'api_key':'UNCONFIGURED_BAMBUDDY_KEY_C4',
      'bambuddy_url':'http://bambuddy:8000',
      'bambuddy_public_url':f'http://127.0.0.1:{BAMBUDDY_SETUP_PORT}',
      'printer_id':-1,
      'legacy_station_token_enabled':False,
      'station_token_scope_enforcement':True,
      'station_token_sha256':hashlib.sha256(secrets.token_hex(32).encode('ascii')).hexdigest(),
      'web_auth':{
       'version':1,'username':'admin','algorithm':'pbkdf2-sha256',
       'iterations':600000,'salt_hex':salt.hex(),
       'password_hash_hex':password_hash,'epoch':secrets.token_hex(16)},
      'web_auth_api_enforcement':True,
    }

def compose_text(ip,port,station_ip):
    station_ip=station_address(station_ip,ip)
    # An egress-capable private network allows future LAN printer discovery.
    # Only gateway is published and only at the selected host IP.
    return f'''name: {PROJECT}
services:
  bambuddy:
    image: {BAMBUDDY}
    restart: unless-stopped
    environment:
      TZ: Europe/Paris
      PORT: "8000"
    volumes:
      - bambuddy_data:/app/data
      - bambuddy_logs:/app/logs
    ports:
      - "127.0.0.1:{BAMBUDDY_SETUP_PORT}:8000"
    networks: [private]
  bridge:
    build:
      context: ./build/bridge
    image: {PROJECT}-bridge:130-c5
    restart: unless-stopped
    depends_on:
      bambuddy:
        condition: service_healthy
    environment:
      WYLYN_CONFIG: /config/config.json
      WYLYN_DB: /data/wylyn3d_bridge.sqlite3
      WYLYN_STATION_HOST: station-host.invalid
      WYLYN_BRIDGE_PUBLIC_URL: {public_url(ip,port)}
      WYLYN_W3_WEB_BASE: {public_url(ip,port)}
      WYLYN_ENABLE_SIMULATION: "false"
      WYLYN_CORS_ORIGINS: {public_url(ip,port)}
      WYLYN_SPOOLBUDDY_DEVICE_ID: wylyn3d-new-install
      WYLYN_NFC_DEVICE_ID: wylyn3d-new-install
      WYLYN_REAL_NFC_STATE: /data/real_nfc_demo_state.json
    volumes:
      - ./secrets/config:/config:ro
      - bridge_data:/data
    networks: [private]
    healthcheck:
      test: ["CMD", "python", "-c", "import urllib.request;urllib.request.urlopen('http://127.0.0.1:18110/api/health',timeout=5).read()"]
      interval: 20s
      timeout: 8s
      retries: 6
      start_period: 45s
  web:
    build:
      context: ./build/web
    image: {PROJECT}-web:130-c5
    restart: unless-stopped
    depends_on:
      bridge:
        condition: service_healthy
    networks: [private]
  gateway:
    image: {GATEWAY_IMAGE}
    restart: unless-stopped
    depends_on:
      web:
        condition: service_started
    ports:
      - "{ip}:{port}:443"
    volumes:
      - ./gateway.conf:/etc/nginx/conf.d/default.conf:ro
      - ./secrets/tls/server.crt:/etc/w3tls/server.crt:ro
      - ./secrets/tls/server.key:/etc/w3tls/server.key:ro
    networks: [private]
  station-http:
    image: {GATEWAY_IMAGE}
    restart: unless-stopped
    depends_on:
      bridge:
        condition: service_healthy
    user: "101:101"
    cap_drop: [ALL]
    security_opt: ["no-new-privileges:true"]
    read_only: true
    tmpfs:
      - /var/cache/nginx:mode=1777
      - /run:mode=1777
      - /tmp:mode=1777
    mem_limit: 64m
    pids_limit: 64
    ports:
      - "{ip}:{STATION_PORT}:8080/tcp"
    volumes:
      - ./station-http.conf:/etc/nginx/conf.d/default.conf:ro
    networks: [private]
networks:
  private:
    internal: false
volumes:
  bambuddy_data:
  bambuddy_logs:
  bridge_data:
'''

def gateway_conf():
    return '''# Wylyn3D fresh install — HTTPS entrypoint only, no Bambuddy port published.
server {
    listen 443 ssl;
    server_name _;
    ssl_certificate /etc/w3tls/server.crt;
    ssl_certificate_key /etc/w3tls/server.key;
    ssl_protocols TLSv1.2 TLSv1.3;
    add_header Cache-Control "no-store" always;
    location / {
        proxy_pass http://web:80;
        proxy_http_version 1.1;
        proxy_set_header Host $host;
        proxy_set_header X-Real-IP $remote_addr;
        proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
        proxy_set_header X-Forwarded-Proto https;
        proxy_set_header Upgrade $http_upgrade;
        proxy_set_header Connection "upgrade";
        proxy_read_timeout 3600s;
    }
}
'''

# Tiny first-install-only Web wording fix; upstream R5 sources remain immutable.
LAB_PRINTER_NOTICE='Commencez par enregistrer votre imprimante dans Bambuddy. Ne connectez aucune imprimante de production à ce laboratoire.'
FRESH_PRINTER_NOTICE='Commencez par enregistrer votre imprimante dans Bambuddy, puis associez son identifiant au Bridge Wylyn3D.'

def overlay_printer_setup(contents):
    need(contents.count(LAB_PRINTER_NOTICE)==1,'Source Web R5 inattendue')
    return contents.replace(LAB_PRINTER_NOTICE,FRESH_PRINTER_NOTICE)

def write_secret(p,obj):
    with p.open('x',encoding='utf-8') as f:json.dump(obj,f,ensure_ascii=False,sort_keys=True,indent=2)
    p.chmod(0o600)

def runtime_info(root):
    p=root/'metadata.json'
    need(p.is_file() and not p.is_symlink(),'Runtime inexistant')
    data=json.loads(p.read_text(encoding='utf-8'))
    need(data.get('version')==VERSION and data.get('project')==PROJECT and data.get('status')=='PREPARED',
         'Runtime non conforme')
    ip=data['bind_ip'];port=data['port']
    local_binding(ip,port,False)
    station_ip=station_address(data.get('station_ip'),ip)
    need(data.get('station_port')==STATION_PORT,'Port Station inattendu')
    need((root/'compose.yaml').read_text(encoding='utf-8')==compose_text(ip,port,station_ip),'Compose modifié')
    need((root/'gateway.conf').read_text(encoding='utf-8')==gateway_conf(),'Gateway modifiée')
    need((root/'station-http.conf').read_text(encoding='utf-8')==station_http_conf(station_ip),
         'ACL Station modifiee')
    need(data.get('source_manifest_sha256')==RELEASE_MANIFEST_SHA,'Source différente')
    for item in ('metadata.json','secrets/config/config.json','secrets/tls/server.key','compose.yaml','gateway.conf'):
        p=root/item
        need(p.is_file() and not p.is_symlink() and not p.stat().st_mode & 0o077,
             'Fichier absent ou permissions insuffisantes : '+item)
    aclp=root/'station-http.conf'
    need(aclp.is_file() and not aclp.is_symlink() and (aclp.stat().st_mode & 0o777)==0o644,
         'Configuration HTTP Station doit etre lisible par nginx non-root (0644)')
    cfg=json.loads((root/'secrets/config/config.json').read_text(encoding='utf-8'))
    need(cfg.get('bambuddy_url')=='http://bambuddy:8000' and cfg.get('printer_id')==data.get('printer_id'),
         'Config Bambuddy/Printer altérée')
    need(cfg.get('web_auth_api_enforcement') is True and cfg.get('legacy_station_token_enabled') is False,
         'Config sécurité altérée')
    need(cfg.get('web_auth',{}).get('algorithm')=='pbkdf2-sha256', 'Hash admin modifié')
    hashes=sources_ok()
    for name,expected in hashes.items():
        f=root/'build'/name
        if name=='web/printer_setup.js':
            reference=(SOURCES/name).read_text(encoding='utf-8')
            expected=hashlib.sha256(overlay_printer_setup(reference).encode('utf-8')).hexdigest()
        need(f.is_file() and not f.is_symlink() and digest(f)==expected,
             'Source runtime modifiée : '+name)
    need((root/'secrets/tls/server.crt').is_file(),'Certificat manquant')
    return data

def prepare(args):
    sources_ok()
    package_ok()
    root=clean_path(args.runtime)
    need(not root.exists() and root.parent.is_dir() and not root.parent.is_symlink(),
         'Dossier cible déjà existant ou parent absent')
    ip=local_binding(args.bind_ip,args.port)
    station_ip=station_address(args.station_ip,ip)
    need(args.port!=STATION_PORT and args.port!=BAMBUDDY_SETUP_PORT,
         'Conflit de ports HTTPS, HTTP Station ou Bambuddy')
    need(ip!='127.0.0.1','Choisir une adresse LAN de serveur accessible par la Station')
    local_binding(ip,STATION_PORT)
    need(not (ip=='127.0.0.1' and args.port==BAMBUDDY_SETUP_PORT),
         'Le port du Web entre en conflit avec Bambuddy local')
    local_binding('127.0.0.1',BAMBUDDY_SETUP_PORT)
    # No Docker mutation. But fail early for collisions and invalid Compose support.
    docker=docker_preflight();no_existing_project(docker)
    need(shutil.which('openssl') is not None,'OpenSSL absent')
    need(sys.stdin.isatty(),'La création du compte admin exige un terminal interactif')
    pw=getpass.getpass('Nouveau mot de passe admin Wylyn3D (16 caractères min.) : ')
    confirm=getpass.getpass('Confirmer : ')
    need(pw==confirm,'Les mots de passe ne correspondent pas')
    cfg=config_for(ip,args.port,pw)
    del pw,confirm
    old=os.umask(0o077)
    try:
        with tempfile.TemporaryDirectory(prefix='.wylyn3d-prep-',dir=root.parent) as t:
            stage=Path(t)
            (stage/'build').mkdir(mode=0o700)
            shutil.copytree(SOURCES/'bridge',stage/'build'/'bridge')
            shutil.copytree(SOURCES/'web',stage/'build'/'web')
            printer_js=stage/'build/web/printer_setup.js'
            printer_js.write_text(overlay_printer_setup(printer_js.read_text(encoding='utf-8')),encoding='utf-8')
            (stage/'secrets/tls').mkdir(parents=True,mode=0o700)
            (stage/'secrets/config').mkdir(parents=True,mode=0o700)
            write_secret(stage/'secrets/config/config.json',cfg)
            (stage/'compose.yaml').write_text(compose_text(ip,args.port,station_ip),encoding='utf-8')
            (stage/'station-http.conf').write_text(station_http_conf(station_ip),encoding='utf-8')
            (stage/'gateway.conf').write_text(gateway_conf(),encoding='utf-8')
            for f in ('compose.yaml','gateway.conf'):(stage/f).chmod(0o600)
            # Pas de secret dans cette ACL : nginx uid=101 doit pouvoir la lire.
            (stage/'station-http.conf').chmod(0o644)
            run(['openssl','req','-x509','-newkey','rsa:3072','-sha256','-nodes',
                 '-keyout',str(stage/'secrets/tls/server.key'),
                 '-out',str(stage/'secrets/tls/server.crt'),'-days','365',
                 '-subj','/CN=Wylyn3D-Local',
                 '-addext',f'subjectAltName=IP:{ip}'],timeout=40)
            (stage/'secrets/tls/server.key').chmod(0o600)
            (stage/'secrets/tls/server.crt').chmod(0o600)
            write_secret(stage/'metadata.json',{
                'version':VERSION,'project':PROJECT,'status':'PREPARED',
                'bind_ip':ip,'port':args.port,'station_ip':station_ip,'station_port':STATION_PORT,
                'source_manifest_sha256':RELEASE_MANIFEST_SHA,
                'origin':'NEW_INSTALL_ONLY','migration':False,
                'printer_id':-1,'bambuddy_image':BAMBUDDY})
            # Validate runtime in its temporary location before the atomic move.
            runtime_info(stage)
            p=run([*docker,'compose','-p',PROJECT,'-f',str(stage/'compose.yaml'),'config','--quiet'],
                  raise_on_error=False,timeout=35)
            need(p.returncode==0,'Compose invalide')
            need(not root.exists(),'Destination devenue occupée')
            os.rename(stage,root)
        print('PRÉPARATION TERMINÉE : aucun conteneur créé, runtime : '+str(root))
        print('URL Web prévue : '+public_url(ip,args.port)+' (certificat local autosigné)')
        print('URL Station HTTP-LAN : http://'+ip+':'+str(STATION_PORT)+(' (AUCUNE STATION AUTORISEE : deny all)' if station_ip==STATION_IP_PENDING else ' (Station autorisee '+station_ip+')'))
        print('Prochaine étape : vérifier le démarrage sur une machine/lab neuf.')
    finally:os.umask(old)

def compose(root):return ['-p',PROJECT,'-f',str(root/'compose.yaml')]

def fresh_preflight(args):
    root=clean_path(args.runtime)
    data=runtime_info(root)
    docker=docker_preflight()
    no_existing_project(docker)
    local_binding(data['bind_ip'],data['port'])
    station_address(data['station_ip'],data['bind_ip'])
    local_binding(data['bind_ip'],STATION_PORT)
    need(not (data['bind_ip']=='127.0.0.1' and data['port']==BAMBUDDY_SETUP_PORT),
         'Conflit de ports HTTPS/Bambuddy')
    local_binding('127.0.0.1',BAMBUDDY_SETUP_PORT)
    p=run([*docker,'compose',*compose(root),'config','--quiet'],raise_on_error=False,timeout=30)
    need(p.returncode==0,'Compose config non valide')
    need(not (root/'start-once.json').exists(),'Un lancement a déjà été tenté. Aucun replay')
    return root,data,docker

def cmd_install(args):
    need(args.confirm_fresh_installation,'Confirmation explicite requise')
    root,data,docker=fresh_preflight(args)
    marker=root/'start-once.json'
    with os.fdopen(os.open(marker,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'w',encoding='utf-8') as f:
        json.dump({'version':VERSION,'event':'START_ATTEMPT_ONCE','project':PROJECT,'time':time.time()},f)
        f.flush();os.fsync(f.fileno())
    print('MARQUEUR SCELLÉ : aucun second lancement automatique.')
    # From here every failure leaves containers, volumes and marker intact.
    # No migrations, no removal of volumes, no cleanup, no reinstall.
    print('Construction des images Bridge et Web...')
    run([*docker,'compose',*compose(root),'build','bridge','web'],timeout=1500)
    print('Acquisition des images Bambuddy 1.3.0 et Gateway...')
    run([*docker,'compose',*compose(root),'pull','--ignore-buildable','bambuddy','gateway'],timeout=900)
    print('Démarrage des 5 services...')
    run([*docker,'compose',*compose(root),'up','-d','--no-build','--pull','never','--no-recreate'],timeout=240)
    print('Docker a accepté le démarrage. Vérifier immédiatement avec `status`.')
    cmd_status(args)

def cmd_status(args):
    root=clean_path(args.runtime)
    data=runtime_info(root)
    docker=docker_preflight()
    p=run([*docker,'compose',*compose(root),'ps','--format','json'],raise_on_error=False,timeout=40)
    if p.returncode:refuse('Impossible de lire l’état Docker')
    rows=[]
    for line in p.stdout.splitlines():
        try:
            obj=json.loads(line)
            rows.extend(obj if isinstance(obj,list) else [obj])
        except json.JSONDecodeError:pass
    print('Wylyn3D — '+VERSION+' — projet '+PROJECT)
    for svc in ('bambuddy','bridge','web','gateway','station-http'):
        found=[x for x in rows if x.get('Service')==svc]
        if found:print(f"{svc}: {found[0].get('State')} / {found[0].get('Health','non défini')}")
        else:print(svc+': absent')
    context=ssl.create_default_context(cafile=str(root/'secrets/tls/server.crt'))
    url=public_url(data['bind_ip'],data['port'])+'/'
    try:
        with urllib.request.urlopen(url,context=context,timeout=8) as response:
            print('HTTPS : '+str(response.status)+' ('+url+')')
    except (urllib.error.URLError,ssl.SSLError,TimeoutError) as exc:
        print('HTTPS : non confirmé ('+type(exc).__name__+')')
    print('Attention : compte administrateur Wylyn3D ≠ compte administrateur Bambuddy.')
    print('Administration Bambuddy uniquement sur 127.0.0.1:'+str(BAMBUDDY_SETUP_PORT)+' (tunnel SSH depuis un autre PC).')
    print('Station HTTP (LAN uniquement) : http://'+data['bind_ip']+':'+str(STATION_PORT))
    print('Station HTTP : '+('FERME (deny all), adresse non connue : ne pas contacter la Station.' if data['station_ip']==STATION_IP_PENDING else 'IPv4 autorisee '+data['station_ip']+' ; configurer URL apres appairage.'))
    print('Imprimante/Station non encore configurees; aucun flash inclus.')



# C3: one read-only acceptance command for a fresh install. No API login,
# printer writes, Docker build/restart or access to legacy installations.
# We intentionally do not interpret a successful `docker compose up` as proof
# that Bambuddy 1.3.0, Bridge and TLS are working together.
class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self,request,fp,code,msg,headers,newurl):
        return None


def probe_get(url,*,cafile=None,max_bytes=6*1024*1024):
    need(url.startswith('http://127.0.0.1:'+str(BAMBUDDY_SETUP_PORT)+'/') or
         url.startswith('https://'), 'Destination de diagnostic interdite')
    handlers=[urllib.request.ProxyHandler({}),NoRedirect()]
    if cafile is not None:
        handlers.append(urllib.request.HTTPSHandler(context=ssl.create_default_context(cafile=str(cafile))))
    opener=urllib.request.build_opener(*handlers)
    req=urllib.request.Request(url,method='GET',headers={'Cache-Control':'no-store'})
    try:
        try:
            res=opener.open(req,timeout=12)
        except urllib.error.HTTPError as e:
            res=e
        with res:
            status=res.status
            content_type=res.headers.get('Content-Type','').lower()
            body=res.read(max_bytes+1)
    except (urllib.error.URLError,TimeoutError,ssl.SSLError) as exc:
        refuse('Sonde GET indisponible : '+type(exc).__name__)
    need(len(body)<=max_bytes,'Réponse GET excessive')
    return status,content_type,body


def json_get(url,*,cafile=None,max_bytes=6*1024*1024,expected=200):
    status,content_type,raw=probe_get(url,cafile=cafile,max_bytes=max_bytes)
    need(status==expected,'Statut HTTP inattendu sur une sonde GET : '+str(status))
    need('json' in content_type,'Réponse JSON attendue')
    try:return json.loads(raw)
    except (ValueError,UnicodeError):refuse('Réponse GET JSON illisible')


def probe_http_station_denial(bind_ip):
    target='http://'+bind_ip+':'+str(STATION_PORT)+'/api/health'
    opener=urllib.request.build_opener(urllib.request.ProxyHandler({}),NoRedirect())
    try:
        request=urllib.request.Request(target,method='GET',headers={'Cache-Control':'no-store'})
        with opener.open(request,timeout=7) as response:
            response.read(1024)
            return response.status
    except urllib.error.HTTPError as exc:
        exc.read(1024)
        return exc.code
    except (urllib.error.URLError,TimeoutError):
        refuse('Sonde locale ACL HTTP Station indisponible')

def exact_published_ports(ports):
    result=[]
    for key,bindings in (ports or {}).items():
        if bindings is None:continue
        need(isinstance(bindings,list),'Ports Docker invalides')
        for x in bindings:
            need(isinstance(x,dict),'Port Docker invalide')
            result.append((key,x.get('HostIp'),x.get('HostPort')))
    return sorted(result)


def validate_docker_service(svc,info,root,bind_ip,port,station_ip=None):
    """Inspect a single fixed-name, fixed-project container, without changes."""
    need(isinstance(info,dict),'Docker inspect inattendu')
    need(info.get('Name')=='/'+PROJECT+'-'+svc+'-1',
         'Le nom du conteneur ne correspond pas au projet neuf')
    config=info.get('Config') or {}
    labels=config.get('Labels') or {}
    need(labels.get('com.docker.compose.project')==PROJECT and
         labels.get('com.docker.compose.service')==svc,
         'Le conteneur ne porte pas les labels de l’installation neuve')
    wanted_images={'bambuddy':BAMBUDDY,'bridge':PROJECT+'-bridge:130-c5',
                   'web':PROJECT+'-web:130-c5','gateway':GATEWAY_IMAGE,
                   'station-http':GATEWAY_IMAGE}
    need(config.get('Image')==wanted_images[svc],'Image conteneur différente du Compose validé')
    state=info.get('State') or {}
    need(state.get('Running') is True and state.get('Status')=='running',
         'Service non démarré : '+svc)
    if svc in ('bambuddy','bridge'):
        need((state.get('Health') or {}).get('Status')=='healthy',
             'Service non healthy : '+svc)
    networks=(info.get('NetworkSettings') or {}).get('Networks') or {}
    need(set(networks)=={PROJECT+'_private'},'Réseau Docker inattendu : '+svc)
    ports=exact_published_ports((info.get('NetworkSettings') or {}).get('Ports'))
    if svc=='gateway':
        expected=[('443/tcp',bind_ip,str(port))]
    elif svc=='station-http':
        expected=[('8080/tcp',bind_ip,str(STATION_PORT))]
    elif svc=='bambuddy':
        expected=[('8000/tcp','127.0.0.1',str(BAMBUDDY_SETUP_PORT))]
    else:expected=[]
    need(ports==expected,'Publication de ports Docker inattendue : '+svc)
    mounts=info.get('Mounts') or []
    got=set()
    for m in mounts:
        need(isinstance(m,dict),'Montage Docker illisible')
        name=m.get('Name') if m.get('Type')=='volume' else str(m.get('Source'))
        got.add((name,m.get('Destination'),m.get('RW')))
    volumes={
      'bambuddy':{(PROJECT+'_bambuddy_data','/app/data',True),
                  (PROJECT+'_bambuddy_logs','/app/logs',True)},
      'bridge':{(PROJECT+'_bridge_data','/data',True),
                (str((root/'secrets/config').resolve()),'/config',False)},
      'web':set(),
      'station-http':{(str((root/'station-http.conf').resolve()),
                       '/etc/nginx/conf.d/default.conf',False)},
      'gateway':{(str((root/'gateway.conf').resolve()),'/etc/nginx/conf.d/default.conf',False),
                 (str((root/'secrets/tls/server.crt').resolve()),'/etc/w3tls/server.crt',False),
                 (str((root/'secrets/tls/server.key').resolve()),'/etc/w3tls/server.key',False)},
    }
    need(got==volumes[svc],'Montages Docker inattendus : '+svc)
    if svc=='station-http':
        need(station_ip is not None,'Station IPv4 absente du diagnostic')
        expected_conf=station_http_conf(station_ip)
        need((root/'station-http.conf').read_text(encoding='utf-8')==expected_conf,
             'ACL HTTP Station non conforme')
        need(config.get('User')=='101:101','HTTP Station non-root attendu')
        host_cfg=info.get('HostConfig') or {}
        need(host_cfg.get('ReadonlyRootfs') is True, 'HTTP Station: rootfs doit etre RO')
        need('ALL' in (host_cfg.get('CapDrop') or []),'HTTP Station: capabilities non protegees')
    return True


def doctor_check(root,data,docker):
    """GET-only runtime validation, no migration or business POST."""
    need((root/'start-once.json').is_file() and not (root/'start-once.json').is_symlink(),
         'Démarrage initial non attesté ; utiliser preflight avant install')
    try:
        start=json.loads((root/'start-once.json').read_text(encoding='utf-8'))
    except (OSError,ValueError) as exc:
        refuse('Marqueur de premier lancement illisible')
    need(start.get('project')==PROJECT and start.get('event')=='START_ATTEMPT_ONCE',
         'Marqueur de démarrage inattendu')
    for svc in ('bambuddy','bridge','web','gateway','station-http'):
        p=run([*docker,'inspect',PROJECT+'-'+svc+'-1','--format','{{json .}}'],
              timeout=25,raise_on_error=False)
        need(p.returncode==0,'Service Docker absent : '+svc)
        try:info=json.loads(p.stdout)
        except ValueError:refuse('Docker inspect illisible : '+svc)
        validate_docker_service(svc,info,root,data['bind_ip'],data['port'],data['station_ip'])

    # The two services tested by HTTP have no authenticated browser session.
    spec=json_get('http://127.0.0.1:'+str(BAMBUDDY_SETUP_PORT)+'/openapi.json')
    version=(spec.get('info') or {}).get('version') if isinstance(spec,dict) else None
    need(isinstance(version,str) and version.startswith('1.3.0'),
         'Version HTTP Bambuddy différente de 1.3.0')
    url=public_url(data['bind_ip'],data['port'])
    ca=root/'secrets/tls/server.crt'
    health=json_get(url+'/api/health',cafile=ca,max_bytes=100000)
    need(isinstance(health,dict) and health.get('bridge')=='ok' and
         health.get('bambuddy')=='ok' and health.get('printer_id')==data['printer_id'],
         'Santé Bridge/Bambuddy ou imprimante non conforme')
    # The host is not a Station: the dedicated HTTP entry must deny it.
    need(probe_http_station_denial(data['bind_ip'])==403,
         'HTTP Station accessible depuis le serveur sans ACL')
    auth=json_get(url+'/api/auth/web/status',cafile=ca,max_bytes=100000)
    need(isinstance(auth,dict) and auth.get('configured') is True and
         auth.get('authenticated') is False and auth.get('business_apis_protected') is True and
         auth.get('mode')=='phase5b-enforced',
         'Protection des API Web inattendue')
    # No cookie, no bearer. The business API must not be publicly readable.
    json_get(url+'/api/bambuddy/spools',cafile=ca,max_bytes=100000,expected=401)
    status,content,body=probe_get(url+'/',cafile=ca,max_bytes=1000000)
    need(status==200 and ('text/html' in content) and (b'<html' in body.lower()),
         'Page Web HTTPS indisponible')
    return {'version':VERSION,'project':PROJECT,'bambuddy_version':version,
            'printer_id':data['printer_id'],'docker_services':5,
            'bambuddy_healthy':True,'bridge_healthy':True,
            'https_web':200,'https_health':200,'anonymous_spools':401,'station_http_host_denied':403,
            'station_acl_pending':data['station_ip']==STATION_IP_PENDING,'station_paired':None,'station_physical_tested':False,
            'read_only':True}


def cmd_doctor(args):
    root=clean_path(args.runtime)
    data=runtime_info(root)
    docker=docker_preflight()
    result=doctor_check(root,data,docker)
    if args.json:
        print(json.dumps(result,ensure_ascii=False,sort_keys=True))
    else:
        print('===== WYLYN3D C4 : DIAGNOSTIC INSTALLATION NEUVE =====')
        print('Bambuddy :',result['bambuddy_version'],'; Bridge healthy ; HTTPS',result['https_health'])
        print('Web HTTPS : 200 ; API anonymes : 401 ; HTTP Station hote : 403 ; Docker : 5 services')
        if data['printer_id']==-1:
            print('À FAIRE : ajouter l’imprimante dans Bambuddy puis configure-printer --id NUMÉRO')
        else:
            print('Imprimante Bambuddy associée au Bridge : #'+str(data['printer_id']))
        print('À FAIRE : '+('découvrir IPv4 de Station et exécuter authorize-station après confirmation.' if data['station_ip']==STATION_IP_PENDING else 'appairage et test réel de la Station dans le Web'))
        print('===== DIAGNOSTIC LECTURE SEULE RÉUSSI ; STATION NON QUALIFIÉE =====')
    return result

def verified_local_bambuddy_printers(docker):
    """Read IDs and names from *this* install's Bambuddy volume, without API auth."""
    container=PROJECT+'-bambuddy-1'
    detail=json.loads(run([*docker,'inspect',container,'--format','{{json .}}'],timeout=30).stdout)
    need(detail.get('Name')=='/'+container,'Bambuddy installé introuvable ou identité inattendue')
    conf=detail.get('Config') or {}
    labels=conf.get('Labels') or {}
    need(labels.get('com.docker.compose.project')==PROJECT and
         labels.get('com.docker.compose.service')=='bambuddy',
         'Conteneur Bambuddy hors projet Wylyn3D')
    need(conf.get('Image')==BAMBUDDY,'Image Bambuddy non épinglée à v1.3.0')
    state=detail.get('State') or {}
    need(state.get('Running') is True and
         (state.get('Health') or {}).get('Status')=='healthy',
         'Bambuddy non sain')
    mounts=detail.get('Mounts') or []
    need(any(m.get('Type')=='volume' and m.get('Name')==PROJECT+'_bambuddy_data'
             and m.get('Destination')=='/app/data' and m.get('RW') is True
             for m in mounts),'Volume Bambuddy inattendu')
    # Parameter-free SQL fixed in source, SQLite is opened read-only and set
    # query_only, do not enumerate any authentication data or printer secrets.
    reader=("import json,sqlite3; "
            "db=sqlite3.connect('file:/app/data/bambuddy.db?mode=ro',uri=True,timeout=5); "
            "db.execute('PRAGMA query_only=ON'); "
            "rows=db.execute('SELECT id,name FROM printers ORDER BY id').fetchall(); "
            "print(json.dumps([{'id':i,'name':n} for i,n in rows])); db.close()")
    raw=run([*docker,'exec',container,'python3','-B','-c',reader],timeout=35).stdout
    need(0<len(raw)<250000,'Réponse SQLite Bambuddy absente ou excessive')
    records=json.loads(raw)
    need(isinstance(records,list) and len(records)<=10000,
         'Liste d’imprimantes SQLite inattendue')
    need(all(isinstance(p,dict) and isinstance(p.get('id'),int)
             and not isinstance(p.get('id'),bool) and p['id']>0
             and isinstance(p.get('name'),str) and len(p['name'])<101
             for p in records),'Entrée d’imprimante SQLite invalide')
    return records

def configure_printer(args):
    """Finish first-install printer enrollment, never touch other projects."""
    need(args.confirm_first_printer,'Confirmation explicite requise')
    need(isinstance(args.id,int) and 1 <= args.id < 2147483647, 'ID Bambuddy invalide')
    root=clean_path(args.runtime)
    data=runtime_info(root)
    need(data.get('printer_id')==-1, 'Imprimante déjà configurée : ne pas écraser')
    need((root/'start-once.json').is_file(),'Démarrage initial absent')
    mark=root/'printer-setup-once.json'
    need(not mark.exists(),'Configuration d’imprimante déjà tentée')
    docker=docker_preflight()
    res=run([*docker,'compose',*compose(root),'ps','-q','bridge'],timeout=30)
    ids=[x for x in res.stdout.splitlines() if x.strip()]
    need(len(ids)==1 and len(ids[0])>=12,'Un seul Bridge Wylyn3D doit être en cours')
    info=json.loads(run([*docker,'inspect',ids[0],'--format','{{json .}}'],timeout=30).stdout)
    need(info.get('Name')=='/'+PROJECT+'-bridge-1','Conteneur Bridge inattendu')
    labels=(info.get('Config') or {}).get('Labels') or {}
    need(labels.get('com.docker.compose.project')==PROJECT and
         labels.get('com.docker.compose.service')=='bridge','Labels projet incorrects')
    expected=str((root/'secrets/config').resolve())
    mounts=info.get('Mounts') or []
    need(any(m.get('Source')==expected and m.get('Destination')=='/config' and m.get('RW') is False for m in mounts),
         'Volume de configuration Bridge inattendu')
    need((info.get('State') or {}).get('Running') is True,'Bridge hors ligne')
    # C3.1: Bambuddy 1.3.0 requires authentication on GET /api/v1/printers/.
    # Validate the exact Docker container and query ONLY its printer IDs/names
    # in SQLite read-only mode, before any marker or runtime modification.
    catalogue=verified_local_bambuddy_printers(docker)
    if isinstance(catalogue,list):
        entries=catalogue
    elif isinstance(catalogue,dict):
        entries=next((catalogue[k] for k in ('printers','items','results','data')
                      if isinstance(catalogue.get(k),list)), [])
    else: entries=[]
    found=[]
    for entry in entries:
        if not isinstance(entry,dict):continue
        try: ident=int(entry.get('id') or entry.get('printer_id'))
        except (TypeError,ValueError):continue
        if ident == args.id: found.append(entry)
    need(len(found)==1,'ID imprimante inexistant ou ambigu dans Bambuddy 1.3.0')
    # Freeze one attempt before changing the configuration or touching Docker.
    with os.fdopen(os.open(mark,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'w',encoding='utf-8') as f:
        json.dump({'event':'FIRST_PRINTER_SETUP_ONCE','id':args.id,'bridge_id':ids[0],'time':time.time()},f)
        f.flush();os.fsync(f.fileno())
    cfgp=root/'secrets/config/config.json'
    before=cfgp.read_bytes()
    cfg=json.loads(before)
    need(cfg.get('printer_id')==-1,'Config déjà mise à jour ; arrêt')
    # Backup retained for forensics; never upload or print its secrets.
    bk=root/'secrets/config-before-printer-setup.json'
    with os.fdopen(os.open(bk,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'wb') as f:
        f.write(before);f.flush();os.fsync(f.fileno())
    cfg['printer_id']=args.id
    temp=cfgp.with_name('.config-next.json')
    with os.fdopen(os.open(temp,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'w',encoding='utf-8') as f:
        json.dump(cfg,f,ensure_ascii=False,sort_keys=True,indent=2)
        f.flush();os.fsync(f.fileno())
    os.replace(temp,cfgp)
    data['printer_id']=args.id
    mp=root/'metadata.json';mtemp=root/'.metadata-next.json'
    with os.fdopen(os.open(mtemp,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'w',encoding='utf-8') as f:
        json.dump(data,f,ensure_ascii=False,sort_keys=True,indent=2)
        f.flush();os.fsync(f.fileno())
    os.replace(mtemp,mp)
    runtime_info(root)
    run([*docker,'compose',*compose(root),'restart','bridge'],timeout=180)
    print('IMPRIMANTE CONFIGURÉE : Bambuddy #'+str(args.id)+' ; Bridge redémarré une fois.')
    print('Créer une clé API dans Bambuddy, puis appeler link-bambuddy-key --confirm-first-key.')


# C3: First-install Bambuddy API key linking, after authenticated Bambuddy setup.
# An unknown local random key is never treated as a registered Bambuddy API key.
C3_BAMBUDDY_SCOPES = frozenset({
    'printers:read', 'inventory:read', 'inventory:create', 'inventory:update',
    'inventory:delete', 'printers:control', 'queue:create', 'library:upload',
    'archives:create', 'projects:create', 'maintenance:create'
})

class C3NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self,request,fp,code,msg,headers,newurl):return None

def c3_get_api(path,key):
    need(path in ('/auth/me','/printers/','/inventory/spools'), 'Route Bambuddy inattendue')
    need(re.fullmatch(r'bb_[A-Za-z0-9_-]{20,250}',key) is not None,
         'Format de clé API Bambuddy invalide')
    request=urllib.request.Request(
        'http://127.0.0.1:'+str(BAMBUDDY_SETUP_PORT)+'/api/v1'+path,
        headers={'X-API-Key':key,'Accept':'application/json'},method='GET')
    opener=urllib.request.build_opener(urllib.request.ProxyHandler({}),C3NoRedirect())
    try:
        with opener.open(request,timeout=12) as response:
            need(response.status==200 and 'json' in response.headers.get('Content-Type','').lower(),
                 'Bambuddy API : statut/format inattendu')
            raw=response.read(1500001)
            need(len(raw)<=1500000,'Réponse Bambuddy trop volumineuse')
            return json.loads(raw)
    except urllib.error.HTTPError as exc:
        refuse('Clé refusée par Bambuddy : HTTP '+str(exc.code))
    except (urllib.error.URLError,TimeoutError) as exc:
        refuse('Bambuddy ne répond pas : '+type(exc).__name__)

def c3_check_key(key,printer_id):
    identity=c3_get_api('/auth/me',key)
    need(isinstance(identity,dict) and isinstance(identity.get('permissions'),list),
         'Permissions de la clé absentes')
    missing=C3_BAMBUDDY_SCOPES.difference(identity['permissions'])
    need(not missing,'Permissions Bambuddy manquantes : '+', '.join(sorted(missing)))
    printers=c3_get_api('/printers/',key)
    need(isinstance(printers,list) and sum(isinstance(row,dict) and
         row.get('id')==printer_id for row in printers)==1,
         'Imprimante sélectionnée non accessible avec cette clé')
    need(isinstance(c3_get_api('/inventory/spools',key),(list,dict)),
         'Inventaire Bambuddy inaccessible')

def c3_link_bambuddy_key(args):
    """One-shot key linking on a prepared, existing C3 runtime. NO migrations."""
    need(args.confirm_first_key,'Confirmation explicite requise (--confirm-first-key)')
    root=clean_path(args.runtime)
    meta=runtime_info(root)
    pid=meta.get('printer_id')
    need(isinstance(pid,int) and pid>0,'Associer d’abord une imprimante Bambuddy')
    need((root/'start-once.json').is_file() and
         (root/'printer-setup-once.json').is_file(),'Étapes précédentes non validées')
    cfgp=root/'secrets/config/config.json'
    raw=cfgp.read_bytes()
    cfg=json.loads(raw)
    need(cfg.get('api_key')=='UNCONFIGURED_BAMBUDDY_KEY_C4',
         'Clé déjà liée ou configuration inattendue : aucun remplacement')
    mark=root/'bambuddy-key-link-once.json'
    backup=root/'secrets/config-before-bambuddy-key-c4.json'
    temp=root/'secrets/config/.config-key-next-c4.json'
    need(not any(p.exists() or p.is_symlink() for p in (mark,backup,temp)),
         'Marqueur ou sauvegarde existant : refus de deuxième liaison')
    docker=docker_preflight()
    verified_local_bambuddy_printers(docker)
    # Never accept the key on the command line or print it.
    key=getpass.getpass('Clé API Bambuddy bb_... (masquée) : ').strip()
    c3_check_key(key,pid)
    # Marker is sealed BEFORE first change. It stores NO authentication material.
    with os.fdopen(os.open(mark,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'w') as f:
        json.dump({'event':'BAMBUDDY_FIRST_KEY_LINK_C4','project':PROJECT,
                   'printer_id':pid,'prior_config_sha256':hashlib.sha256(raw).hexdigest(),
                   'created_at':time.time()},f);f.flush();os.fsync(f.fileno())
    with os.fdopen(os.open(backup,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'wb') as f:
        f.write(raw);f.flush();os.fsync(f.fileno())
    cfg['api_key']=key
    with os.fdopen(os.open(temp,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'w') as f:
        json.dump(cfg,f,sort_keys=True,ensure_ascii=False,indent=2);f.flush();os.fsync(f.fileno())
    os.replace(temp,cfgp)
    del key
    # Exactly one restart, never retry automatically on a failed health check.
    run([*docker,'compose',*compose(root),'restart','bridge'],timeout=180)
    url=public_url(meta['bind_ip'],meta['port'])+'/api/health'
    ca=root/'secrets/tls/server.crt'
    good=False
    for _ in range(15):
        try:
            body=json_get(url,cafile=ca,max_bytes=100000)
            if (isinstance(body,dict) and body.get('bridge')=='ok' and
                body.get('bambuddy')=='ok' and body.get('printer_id')==pid):
                good=True;break
        except (Refus,OSError,urllib.error.URLError,ssl.SSLError,TimeoutError,ValueError):pass
        time.sleep(2)
    need(good,'Bridge non confirmé après liaison : NE PAS RELANCER ; audit nécessaire')
    print('C5 : clé Bambuddy liée, Bridge sain, imprimante confirmée. Clé jamais affichée.')
    print('C5 : relancer doctor (lecture seule). Ne pas répéter link-bambuddy-key.')


def authorize_station(args):
    """One-shot fail-closed ACL promotion AFTER USB/LAN discovery; never runs from prepare."""
    need(args.confirm_station_ip,'Confirmation de l IPv4 de la Station obligatoire')
    root=clean_path(args.runtime)
    data=runtime_info(root)
    need(data['station_ip']==STATION_IP_PENDING,
         'Acces Station deja configure : pas de remplacement automatique')
    new_ip=station_address(args.ip,data['bind_ip'])
    need(new_ip!=STATION_IP_PENDING,'Adresse non attribuee : conserver deny all')
    need((root/'start-once.json').is_file(),
         'Le serveur C5 doit etre installe avant autorisation de la Station')
    mark=root/'station-ip-authorize-once.json'
    backup_acl=root/'station-http-before-authorization.conf'
    backup_metadata=root/'metadata-before-station-authorization.json'
    need(not any(x.exists() or x.is_symlink() for x in (mark,backup_acl,backup_metadata)),
         'Autorisation deja tentee ou sauvegarde existante : audit necessaire')
    docker=docker_preflight()
    # Verify the current proxy is the real one from THIS installation.
    inspected=run([*docker,'inspect',PROJECT+'-station-http-1','--format','{{json .}}'],timeout=25)
    try: info=json.loads(inspected.stdout)
    except ValueError:refuse('Inspect Docker de Station illisible')
    validate_docker_service('station-http',info,root,data['bind_ip'],data['port'],STATION_IP_PENDING)
    need(probe_http_station_denial(data['bind_ip'])==403,
         'Refus HTTP non confirme avant changement de l ACL')
    new_acl=station_http_conf(new_ip)
    need('    allow '+new_ip+';' in new_acl and '    deny all;' in new_acl and
         'allow all;' not in new_acl,'Nouvelle ACL non stricte')
    old_acl=(root/'station-http.conf').read_bytes()
    old_meta=(root/'metadata.json').read_bytes()
    updated=dict(data,station_ip=new_ip)
    # A one-shot marker is sealed BEFORE changing any runtime artifact.
    with os.fdopen(os.open(mark,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'w',encoding='utf-8') as fh:
        json.dump({'event':'STATION_ACL_AUTHORIZE_ONCE','project':PROJECT,
                   'ipv4':new_ip,'created_at':time.time()},fh)
        fh.flush();os.fsync(fh.fileno())
    for filename,blob in ((backup_acl,old_acl),(backup_metadata,old_meta)):
        with os.fdopen(os.open(filename,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'wb') as fh:
            fh.write(blob);fh.flush();os.fsync(fh.fileno())
    acl_tmp=root/'.station-http-next.conf'
    with os.fdopen(os.open(acl_tmp,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o644),'w',encoding='utf-8') as fh:
        fh.write(new_acl);fh.flush();os.fsync(fh.fileno())
    acl_tmp.chmod(0o644)
    # Atomic rename: an existing read-only Docker bind mount still points at the
    # old inode. Therefore, RECREATE just station-http (not a container restart).
    os.replace(acl_tmp,root/'station-http.conf')
    meta_tmp=root/'.metadata-station-next.json'
    with os.fdopen(os.open(meta_tmp,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'w',encoding='utf-8') as fh:
        json.dump(updated,fh,ensure_ascii=False,indent=2,sort_keys=True)
        fh.flush();os.fsync(fh.fileno())
    os.replace(meta_tmp,root/'metadata.json')
    runtime_info(root)
    run([*docker,'compose',*compose(root),'up','-d','--no-deps','--no-build',
         '--pull','never','--force-recreate','station-http'],timeout=180)
    now=json.loads(run([*docker,'inspect',PROJECT+'-station-http-1','--format','{{json .}}'],timeout=25).stdout)
    validate_docker_service('station-http',now,root,data['bind_ip'],data['port'],new_ip)
    need(probe_http_station_denial(data['bind_ip'])==403,
         'Controle 403 depuis serveur echoue apres autorisation')
    print('C5 STATION AUTORISEE : IP confirme '+new_ip+' ; HTTP host 403 ; Station non encore testee physiquement.')
    print('Ne pas relancer authorize-station ; continuer appairage et tests reels NFC.')


def main():
    p=argparse.ArgumentParser(description='Wylyn3D installation neuve + Bambuddy 1.3.0 (candidat)')
    sub=p.add_subparsers(dest='action',required=True)
    sub.add_parser('verify')
    x=sub.add_parser('prepare');x.add_argument('--runtime',type=Path,default=DEFAULT_RUNTIME)
    x.add_argument('--bind-ip',required=True);x.add_argument('--port',type=int,default=DEFAULT_PORT)
    x.add_argument('--station-ip',default=STATION_IP_PENDING,help='IPv4 CONFIRMEE de la Station, sinon ACL deny-all par defaut')
    x=sub.add_parser('preflight');x.add_argument('--runtime',type=Path,default=DEFAULT_RUNTIME)
    x=sub.add_parser('install');x.add_argument('--runtime',type=Path,default=DEFAULT_RUNTIME)
    x.add_argument('--confirm-fresh-installation',action='store_true')
    x=sub.add_parser('status');x.add_argument('--runtime',type=Path,default=DEFAULT_RUNTIME)
    x=sub.add_parser('doctor');x.add_argument('--runtime',type=Path,default=DEFAULT_RUNTIME)
    x.add_argument('--json',action='store_true',help='Rapport sans secrets, partageable')
    x=sub.add_parser('authorize-station');x.add_argument('--runtime',type=Path,default=DEFAULT_RUNTIME)
    x.add_argument('--ip',required=True,help='IPv4 LAN CONFIRMEE de la Station')
    x.add_argument('--confirm-station-ip',action='store_true')
    x=sub.add_parser('link-bambuddy-key');x.add_argument('--runtime',type=Path,default=DEFAULT_RUNTIME)
    x.add_argument('--confirm-first-key',action='store_true')
    x=sub.add_parser('configure-printer');x.add_argument('--runtime',type=Path,default=DEFAULT_RUNTIME)
    x.add_argument('--id',required=True,type=int)
    x.add_argument('--confirm-first-printer',action='store_true')
    a=p.parse_args()
    try:
        if a.action=='verify':print('C5 VERIFIE :',len(sources_ok()),'sources,',package_ok(),'fichiers de livraison, ACL HTTP et NFC /data, sans migration')
        elif a.action=='prepare':prepare(a)
        elif a.action=='preflight':
            root,meta,docker=fresh_preflight(a)
            print('PRÉCONTRÔLE OK : runtime et sources intacts, aucun objet Docker existant')
        elif a.action=='install':cmd_install(a)
        elif a.action=='status':cmd_status(a)
        elif a.action=='doctor':cmd_doctor(a)
        elif a.action=='configure-printer':configure_printer(a)
        elif a.action=='authorize-station':authorize_station(a)
        elif a.action=='link-bambuddy-key':c3_link_bambuddy_key(a)
    except (Refus,OSError,ValueError,KeyError,subprocess.TimeoutExpired) as exc:
        print('STOP WYLYN3D : '+str(exc),file=sys.stderr)
        print('Ne pas relancer install ni supprimer de volumes sans audit.',file=sys.stderr)
        sys.exit(2)
    except KeyboardInterrupt:
        print('Interrompu. Si install a été tenté, ne pas le relancer.',file=sys.stderr)
        sys.exit(130)

if __name__=='__main__':main()
