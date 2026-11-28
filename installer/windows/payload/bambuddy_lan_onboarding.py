#!/usr/bin/env python3
"""Two-phase optional Bambuddy LAN onboarding for a NEW Wylyn3D C5.1 installation.

Prototype only: separate from the sealed R16.5.1 installer. Must not be used on
the owner's existing N150 (its independent LAN proxy already works).
No container/volume in the original C5.1 stack is modified or restarted.
"""
from __future__ import annotations

import argparse
import ipaddress
import json
import os
from pathlib import Path
import re
import socket
import ssl
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request

import bambuddy_lan_proxy as base

PROJECT = "wylyn3d"
NAME = base.PROXY_NAME
LABEL = "org.wylyn3d.bambuddy-onboarding"
LABEL_VALUE = "v1"
STATE_DIR = "w3d-bambuddy-lan-onboarding-v1"
STATE_FILE = "state.json"


def need(test: bool, message: str) -> None:
    base.need(test, message)


def ssh_peer(ssh_connection: str | None, bind_ip: str, lan_cidr: str) -> str:
    """Derive initial client IP from SSH transport, not an untrusted GUI field."""
    fields = (ssh_connection or "").split()
    need(len(fields) == 4, "Installation initiale uniquement dans une session SSH")
    client_ip, client_port, ssh_server, ssh_port = fields
    server = base.validate_private_ip(bind_ip)
    client = base.validate_private_ip(client_ip)
    network = base.validate_lan(bind_ip, lan_cidr)
    need(ssh_server == str(server), "Connexion SSH hors IPv4 LAN du serveur")
    need(client in network and client != server, "Client initial hors sous-réseau autorisé")
    need(all(re.fullmatch(r"[0-9]{1,5}", port) and 0 < int(port) <= 65535
             for port in (client_port, ssh_port)), "Ports SSH invalides")
    return str(client)


def nginx_conf(ip: str, cidr: str, port: int, *, phase: str, client_ip: str = "") -> str:
    """The only difference between phases is the client ACL."""
    text = base.conf_for(ip, cidr, port)
    network = base.validate_lan(ip, cidr)
    need(phase in ("bootstrap", "lan"), "Phase de proxy invalide")
    if phase == "bootstrap":
        peer = base.validate_private_ip(client_ip)
        need(peer in network and str(peer) != ip,
             "IP du client de configuration non autorisée")
        # At setup time Bambuddy may not yet have its first account.
        # This source-address allowlist is mandatory until auth is enabled.
        text = text.replace("    allow " + str(network) + ";",
                            "    allow " + str(peer) + "/32;")
    return text


def auth_state() -> dict:
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open("http://127.0.0.1:19444/api/v1/auth/status", timeout=8) as response:
            need(response.status == 200, "Statut Bambuddy inattendu")
            raw = response.read(2049)
            need(len(raw) <= 2048, "Statut Bambuddy trop long")
            status = json.loads(raw)
    except (urllib.error.URLError, ValueError) as exc:
        raise base.Refus("Impossible de vérifier le statut de Bambuddy") from exc
    need(isinstance(status, dict) and
         type(status.get("auth_enabled")) is bool and
         type(status.get("requires_setup")) is bool,
         "Réponse d'authentification non reconnue")
    return status


def path_in_home() -> Path:
    return Path.home() / STATE_DIR


def runtime_check(args: argparse.Namespace) -> tuple[Path, Path]:
    base.conf_for(args.bind_ip, args.lan_cidr, args.port)
    root = args.runtime.expanduser().resolve(strict=True)
    need(root.is_dir() and (root / "metadata.json").is_file(),
         "Runtime C5.1 absent")
    meta = json.loads((root / "metadata.json").read_text("utf-8"))
    need(meta.get("project") == PROJECT and meta.get("bind_ip") == args.bind_ip
         and meta.get("status") == "PREPARED",
         "Runtime différent de l'installation C5.1 ciblée")
    ips = json.loads(base.run("ip", "-j", "-4", "address", "show").stdout)
    need(any(addr.get("local") == args.bind_ip
             for iface in ips for addr in iface.get("addr_info", [])),
         "Adresse LAN absente de ce serveur")
    cert = root / "secrets/tls/server.crt"
    key = root / "secrets/tls/server.key"
    need(cert.is_file() and key.is_file() and
         not cert.is_symlink() and not key.is_symlink(),
         "Certificat/clé locale absents ou non réguliers")
    base.certificate_matches(cert, args.bind_ip)
    base.docker_preflight()
    return cert, key


def ensure_absent(args: argparse.Namespace) -> None:
    need(base.docker("inspect", "--type", "container", NAME, check=False).returncode != 0,
         "Proxy déjà présent: ne pas modifier ni réinstaller")
    root = path_in_home()
    need(not root.exists() and not root.is_symlink(),
         "Dossier de configuration déjà présent: ne pas écraser")
    base.port_check(args.bind_ip, args.port)


def volumes(directory: Path, cert: Path, key: Path) -> list[str]:
    return [
        "--mount", f"type=bind,src={directory / 'config'},dst=/etc/nginx/conf.d,readonly",
        "--mount", f"type=bind,src={cert},dst=/etc/nginx/tls/server.crt,readonly",
        "--mount", f"type=bind,src={key},dst=/etc/nginx/tls/server.key,readonly",
    ]


def test_conf(candidate: Path, cert: Path, key: Path) -> None:
    # Use the same local Nginx image, never pull a replacement.
    volume = [
        "--mount", f"type=bind,src={candidate},dst=/etc/nginx/conf.d/default.conf,readonly",
        "--mount", f"type=bind,src={cert},dst=/etc/nginx/tls/server.crt,readonly",
        "--mount", f"type=bind,src={key},dst=/etc/nginx/tls/server.key,readonly",
    ]
    base.docker("run", "--rm", "--pull", "never", "--network", base.DOCKER_NETWORK,
                *volume, base.NGINX_IMAGE, "nginx", "-t", timeout=45)


def write_once(path: Path, content: str) -> None:
    with path.open("x", encoding="utf-8") as f:
        f.write(content)
        f.flush()
        os.fsync(f.fileno())


def write_state_once(directory: Path, details: dict) -> None:
    write_once(directory / STATE_FILE, json.dumps(details, sort_keys=True, indent=2) + "\n")


def load_state() -> tuple[Path, dict]:
    root = path_in_home()
    need(root.is_dir() and not root.is_symlink(), "État de configuration absent")
    p = root / STATE_FILE
    need(p.is_file() and not p.is_symlink(), "Marqueur d'onboarding absent")
    state = json.loads(p.read_text("utf-8"))
    need(state.get("schema") == 1 and state.get("phase") in ("bootstrap", "lan"),
         "État de configuration non reconnu")
    return root, state


def verify_managed_proxy(root: Path) -> None:
    info = base.container(NAME)
    conf = info.get("Config") or {}
    labels = conf.get("Labels") or {}
    need(labels.get(LABEL) == LABEL_VALUE,
         "Ce conteneur n'a pas été créé par l'outil d'onboarding")
    need((info.get("State") or {}).get("Running") is True,
         "Proxy arrêté : diagnostic manuel requis")
    need(info.get("Image") ==
         (base.container(base.GATEWAY_NAME).get("Image")),
         "Image du proxy différente du Gateway W3D")
    nets = (info.get("NetworkSettings") or {}).get("Networks") or {}
    need(base.DOCKER_NETWORK in nets, "Réseau Docker du proxy incorrect")
    mounts = info.get("Mounts") or []
    need(any(m.get("Source") == str(root / "config") and
             m.get("Destination") == "/etc/nginx/conf.d" and m.get("RW") is False
             for m in mounts), "Configuration Nginx non liée au dossier géré")


def setup_check(args: argparse.Namespace) -> tuple[Path, Path, str]:
    cert, key = runtime_check(args)
    peer = ssh_peer(os.environ.get("SSH_CONNECTION"), args.bind_ip, args.lan_cidr)
    status = auth_state()
    need(status.get("requires_setup") is True,
         "Bambuddy possède déjà un compte: utiliser le proxy LAN authentifié")
    ensure_absent(args)
    return cert, key, peer


def bootstrap(args: argparse.Namespace) -> None:
    need(args.confirm_bootstrap is True, "Confirmation --confirm-bootstrap requise")
    cert, key, peer = setup_check(args)
    root = path_in_home()
    old_umask = os.umask(0o077)
    try:
        root.mkdir(mode=0o700)
        confdir = root / "config"
        confdir.mkdir(mode=0o700)
        config = nginx_conf(args.bind_ip, args.lan_cidr, args.port,
                            phase="bootstrap", client_ip=peer)
        write_once(confdir / "default.conf", config)
        details = {"schema": 1, "phase": "bootstrap", "bind_ip": args.bind_ip,
                   "lan_cidr": args.lan_cidr, "port": args.port,
                   "client_ip": peer, "runtime": str(args.runtime.expanduser().resolve())}
        write_state_once(root, details)
    finally:
        os.umask(old_umask)
    test_conf(root / "config/default.conf", cert, key)
    base.docker("run", "--pull", "never", "-d", "--name", NAME,
                "--restart", "unless-stopped", "--network", base.DOCKER_NETWORK,
                "--label", f"{LABEL}={LABEL_VALUE}",
                "--security-opt", "no-new-privileges", "--memory", "128m",
                "--pids-limit", "100",
                "-p", f"{args.bind_ip}:{args.port}:443",
                *volumes(root, cert, key), base.NGINX_IMAGE, timeout=60)
    print(f"BOOTSTRAP_CREATED: https://{args.bind_ip}:{args.port}")
    print("BOOTSTRAP_ACL=INSTALLER_PC_ONLY")
    print("NEXT=Create Bambuddy admin, then run activate; do not rerun bootstrap")
    print("TLS_NOTICE=Local self-signed certificate may cause a browser warning")


def activate(args: argparse.Namespace) -> None:
    need(args.confirm_activate is True, "Confirmation --confirm-activate requise")
    root, state = load_state()
    need(state["phase"] == "bootstrap", "Proxy non en phase initiale")
    need(ssh_peer(os.environ.get("SSH_CONNECTION"), state["bind_ip"],
                  state["lan_cidr"]) == state["client_ip"],
         "Seul le PC ayant commencé l'installation peut activer le LAN")
    stored = argparse.Namespace(
        bind_ip=state["bind_ip"], lan_cidr=state["lan_cidr"],
        port=state["port"], runtime=Path(state["runtime"]))
    cert, key = runtime_check(stored)
    verify_managed_proxy(root)
    base.auth_preflight()  # requires auth enabled, initial setup completed, anonymous inventory denied
    config_path = root / "config/default.conf"
    expected = nginx_conf(state["bind_ip"], state["lan_cidr"], state["port"],
                          phase="bootstrap", client_ip=state["client_ip"])
    need(config_path.read_text("utf-8") == expected,
         "Configuration initiale modifiée: arrêt sans écriture")
    proposed = nginx_conf(state["bind_ip"], state["lan_cidr"], state["port"], phase="lan")
    candidate = root / "next.cfg"
    write_once(candidate, proposed)
    test_conf(candidate, cert, key)
    # Directory bind mount rather than a single-file bind means atomic rename is visible to Nginx.
    os.replace(candidate, config_path)
    try:
        base.docker("exec", NAME, "nginx", "-t")
        base.docker("exec", NAME, "nginx", "-s", "reload")
    except (base.Refus, subprocess.TimeoutExpired):
        # Restore the restrictive bootstrap ACL if reload or nginx -t fails.
        recovery = root / "restore.cfg"
        write_once(recovery, expected)
        os.replace(recovery, config_path)
        base.docker("exec", NAME, "nginx", "-s", "reload", check=False)
        raise base.Refus("Activation refusée: ACL initiale restaurée")
    updated = dict(state, phase="lan")
    next_state = root / "state.next"
    write_once(next_state, json.dumps(updated, sort_keys=True, indent=2) + "\n")
    os.replace(next_state, root / STATE_FILE)
    print(f"LAN_ACTIVATED=https://{state['bind_ip']}:{state['port']}")
    print("BAMBUDDY_AUTH=ENABLED; NEW_LAN_ACL=" + state["lan_cidr"])


def status(_: argparse.Namespace) -> None:
    root, state = load_state()
    verify_managed_proxy(root)
    if state["phase"] == "lan":
        # Status is used by the Windows assistant as a real gate, not as a UI checkbox.
        base.auth_preflight()
        print("LAN_AUTH_VERIFIED=YES")
    print("PROXY_MANAGED=YES; PHASE=" + state["phase"])
    print("LAN_URL=https://" + state["bind_ip"] + ":" + str(state["port"]))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    for action in ("check", "bootstrap"):
        p = sub.add_parser(action)
        p.add_argument("--bind-ip", required=True)
        p.add_argument("--lan-cidr", required=True)
        p.add_argument("--port", type=int, default=base.DEFAULT_PORT)
        p.add_argument("--runtime", type=Path, default=Path.home() / "wylyn3d-installation")
        if action == "bootstrap":
            p.add_argument("--confirm-bootstrap", action="store_true")
    a = sub.add_parser("activate")
    a.add_argument("--confirm-activate", action="store_true")
    sub.add_parser("status")
    args = parser.parse_args()
    try:
        if args.action == "check":
            cert, key, peer = setup_check(args)
            print("BOOTSTRAP_PREFLIGHT_OK: client " + peer + " ; read-only")
        elif args.action == "bootstrap":
            bootstrap(args)
        elif args.action == "activate":
            activate(args)
        else:
            status(args)
    except (base.Refus, OSError, ValueError, KeyError,
            subprocess.TimeoutExpired, json.JSONDecodeError) as exc:
        print("STOP: " + str(exc), file=sys.stderr)
        sys.exit(2)


if __name__ == "__main__":
    main()
