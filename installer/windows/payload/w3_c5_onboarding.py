#!/usr/bin/env python3
"""Wylyn3D C5 first-install continuation; live actions only on explicit request.

Independent *adapter* around immutable, integrity-checked C5 install.py. This
file must remain separate from the C5 signed package and may only be installed
in the user's home directory by the bundled Windows installer.
"""
from __future__ import annotations
import argparse
import importlib.util
import json
import os
from pathlib import Path
import sys

HOME = Path.home()
SOURCE = HOME / 'WYLYN3D-C5-SANS-IP-STATION-CANDIDAT'
RUNTIME = HOME / 'wylyn3d-installation'
PREFIX = 'W3_SETUP='
KNOWN = frozenset({'NEW', 'READY_PRINTER', 'READY_KEY', 'READY_STATION',
                   'READY_WEB_PAIRING', 'STOP_PARTIAL', 'STOP_UNVERIFIED'})


class Stop(Exception):
    pass


def require(value: bool, message: str):
    if not value:
        raise Stop(message)


def loaded_installer():
    """Load only a locally unpacked C5 with its known delivery manifest."""
    path = SOURCE / 'install.py'
    require(path.is_file() and not path.is_symlink(), 'C5 install.py absent')
    spec = importlib.util.spec_from_file_location('w3_verified_c5', str(path))
    require(spec is not None and spec.loader is not None, 'Import C5 impossible')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    require(module.VERSION == 'P28J-FRESH-INSTALLER-C5', 'Version C5 inattendue')
    # This rejects a modified C5 source, including an altered install.py.
    module.package_ok()
    module.sources_ok()
    return module


def stage(installer=None):
    """State determination makes no changes, and never reports ready on partial."""
    if not RUNTIME.exists() and not SOURCE.exists():
        return {'stage': 'NEW', 'printer_id': None, 'station_ip': None}
    if not RUNTIME.is_dir() or not SOURCE.is_dir() or RUNTIME.is_symlink() or SOURCE.is_symlink():
        return {'stage': 'STOP_PARTIAL', 'printer_id': None, 'station_ip': None}
    try:
        c5 = installer or loaded_installer()
        meta = c5.runtime_info(RUNTIME)
        started = RUNTIME / 'start-once.json'
        if not started.is_file() or started.is_symlink():
            return {'stage': 'STOP_PARTIAL', 'printer_id': None, 'station_ip': None}
        first=json.loads(started.read_text(encoding='utf-8'))
        require(first.get('event')=='START_ATTEMPT_ONCE' and first.get('project')=='wylyn3d',
                'First install marker not valid')
        # Detect interrupted one-shot operations, rather than retrying them.
        pid = meta['printer_id']
        printer_mark = (RUNTIME / 'printer-setup-once.json').is_file()
        key_mark = (RUNTIME / 'bambuddy-key-link-once.json').is_file()
        station_mark = (RUNTIME / 'station-ip-authorize-once.json').is_file()
        cfg = json.loads((RUNTIME / 'secrets/config/config.json').read_text(encoding='utf-8'))
        key_configured = cfg.get('api_key') != 'UNCONFIGURED_BAMBUDDY_KEY_C4'
        ip = meta['station_ip']
        if (pid == -1 and (printer_mark or key_mark or key_configured)) or \
           (pid > 0 and not printer_mark) or (key_mark != key_configured) or \
           (station_mark != (ip != 'PENDING')):
            return {'stage': 'STOP_PARTIAL', 'printer_id': None, 'station_ip': None}
        if printer_mark:
            m=json.loads((RUNTIME/'printer-setup-once.json').read_text(encoding='utf-8'))
            require(m.get('event')=='FIRST_PRINTER_SETUP_ONCE' and m.get('id')==pid,
                    'Printer marker not valid')
        if key_mark:
            m=json.loads((RUNTIME/'bambuddy-key-link-once.json').read_text(encoding='utf-8'))
            require(m.get('event')=='BAMBUDDY_FIRST_KEY_LINK_C4' and m.get('printer_id')==pid,
                    'API key marker not valid')
        if station_mark:
            m=json.loads((RUNTIME/'station-ip-authorize-once.json').read_text(encoding='utf-8'))
            require(m.get('event')=='STATION_ACL_AUTHORIZE_ONCE' and m.get('ipv4')==ip,
                    'Station authorization marker not valid')
        if pid == -1:
            state = 'READY_PRINTER'
        elif not key_mark:
            state = 'READY_KEY'
        elif ip == 'PENDING':
            state = 'READY_STATION'
        else:
            state = 'READY_WEB_PAIRING'
        return {'stage': state, 'printer_id': pid if pid > 0 else None,
                'station_ip': ip if ip != 'PENDING' else None}
    except Exception:
        # Fail closed: do not expose config contents or any credentials.
        return {'stage': 'STOP_UNVERIFIED', 'printer_id': None, 'station_ip': None}


def confirm(prompt: str, expected: str):
    require(sys.stdin.isatty(), 'Action interactive requise')
    value = input(prompt).strip()
    require(value == expected, 'Confirmation non recue')


def printers(c5):
    require(stage(c5)['stage'] == 'READY_PRINTER', 'Etape imprimante indisponible')
    return c5.verified_local_bambuddy_printers(c5.docker_preflight())


def choose_printer(c5):
    records = printers(c5)
    require(records, 'Ajouter d abord une imprimante dans Bambuddy')
    for row in records:
        print('  #{id} : {name}'.format(**row))
    require(len(records) <= 50, 'Trop d imprimantes pour une selection interactive')
    if len(records) == 1:
        ident = records[0]['id']
        print('Imprimante unique detectee : #'+str(ident))
    else:
        raw = input('Numero de l imprimante Bambuddy a associer : ').strip()
        require(raw.isdecimal(), 'Numero Bambuddy invalide')
        ident = int(raw)
    require(ident in {row['id'] for row in records}, 'Numero non present dans Bambuddy')
    confirm('Associer DEFINITIVEMENT la P1S #{} ? Saisir ASSOCIER : '.format(ident), 'ASSOCIER')
    c5.configure_printer(argparse.Namespace(runtime=RUNTIME, id=ident, confirm_first_printer=True))
    print('W3_SETUP_ACTION=PRINTER_COMPLETED')


def link_key(c5):
    require(stage(c5)['stage'] == 'READY_KEY', 'Clé API hors sequence')
    print('Creer une cle API avec les permissions demandees dans Bambuddy.')
    print('La cle sera demandee de maniere masquee par C5, jamais en argument.')
    confirm('Lier cette cle une seule fois ? Saisir LIER : ', 'LIER')
    c5.c3_link_bambuddy_key(argparse.Namespace(runtime=RUNTIME, confirm_first_key=True))
    print('W3_SETUP_ACTION=KEY_COMPLETED')


def authorize_station(c5, ip):
    require(stage(c5)['stage'] == 'READY_STATION', 'Station hors sequence')
    validated = c5.station_address(ip, c5.runtime_info(RUNTIME)['bind_ip'])
    require(validated != 'PENDING', 'IPv4 reelle requise')
    print('Cette adresse doit provenir de la Station connectee au Wi-Fi ou du routeur : '+validated)
    confirm('Autoriser UNE FOIS cette adresse sur HTTP Station ? Saisir AUTORISER : ', 'AUTORISER')
    c5.authorize_station(argparse.Namespace(runtime=RUNTIME, ip=validated, confirm_station_ip=True))
    print('W3_SETUP_ACTION=STATION_ACL_COMPLETED')


def main(argv=None):
    parser = argparse.ArgumentParser(description='Suite de premiere installation Wylyn3D C5')
    sub = parser.add_subparsers(dest='cmd', required=True)
    sub.add_parser('status')
    sub.add_parser('printers')
    sub.add_parser('choose-printer')
    sub.add_parser('link-key')
    s = sub.add_parser('authorize-station')
    s.add_argument('--ip', required=True)
    args = parser.parse_args(argv)
    try:
        if args.cmd == 'status':
            state = stage()
            print(PREFIX + state['stage'])
            print('W3_SETUP_PRINTER='+ (str(state['printer_id']) if state['printer_id'] else 'NONE'))
            print('W3_SETUP_STATION='+ (state['station_ip'] if state['station_ip'] else 'PENDING'))
            return 0 if state['stage'] not in ('STOP_PARTIAL','STOP_UNVERIFIED') else 2
        c5 = loaded_installer()
        if args.cmd == 'printers':
            for p in printers(c5):
                print('W3_PRINTER_ID='+str(p['id'])+' NAME='+json.dumps(p['name'],ensure_ascii=True))
        elif args.cmd == 'choose-printer':
            choose_printer(c5)
        elif args.cmd == 'link-key':
            link_key(c5)
        elif args.cmd == 'authorize-station':
            authorize_station(c5,args.ip)
        return 0
    except (Stop,EOFError,KeyboardInterrupt) as exc:
        print('W3_SETUP_STOP: '+str(exc).replace('\n',' ')[:180],file=sys.stderr)
        return 2
    except Exception as exc:
        # Do not print an exception traceback containing secrets/paths.
        print('W3_SETUP_STOP: '+type(exc).__name__+' ; aucun retry automatique',file=sys.stderr)
        return 2


if __name__ == '__main__':
    raise SystemExit(main())
