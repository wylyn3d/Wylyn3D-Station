#!/usr/bin/env python3
"""Optional Bambuddy HTTPS/LAN companion for an existing Wylyn3D C5.1 install.

Not part of signed R16.5.1 installer. No upgrade, Compose change, data write,
Bridge restart, or Tailscale dependency. Explicit install only; fail closed.
"""
from __future__ import annotations

import argparse
import ipaddress
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import urllib.error
import urllib.request

PROXY_NAME = "w3d-bambuddy-lan-proxy"
BAMBUDDY_NAME = "wylyn3d-bambuddy-1"
GATEWAY_NAME = "wylyn3d-gateway-1"
DOCKER_NETWORK = "wylyn3d_private"
NGINX_IMAGE = "nginx:1.27-alpine"
DEFAULT_PORT = 19447
RESERVED_PORTS = {19443, 19444, 19446}
RFC1918 = tuple(ipaddress.ip_network(n) for n in (
    '10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16'))

NGINX_CONF = r"""map $http_upgrade $connection_upgrade {
    default upgrade;
    '' close;
}
server {
    listen 443 ssl;
    server_name _;
    ssl_certificate /etc/nginx/tls/server.crt;
    ssl_certificate_key /etc/nginx/tls/server.key;
    ssl_protocols TLSv1.2 TLSv1.3;
    server_tokens off;

    allow __LAN_CIDR__;
    deny all;

    location / {
        proxy_pass http://wylyn3d-bambuddy-1:8000;
        proxy_http_version 1.1;
        proxy_set_header Host $http_host;
        proxy_set_header X-Real-IP $remote_addr;
        proxy_set_header X-Forwarded-For $remote_addr;
        proxy_set_header X-Forwarded-Proto https;
        proxy_set_header X-Forwarded-Host $http_host;
        proxy_set_header X-Forwarded-Port __PORT__;
        proxy_set_header Upgrade $http_upgrade;
        proxy_set_header Connection $connection_upgrade;
        proxy_read_timeout 3600s;
        proxy_buffering off;
    }
}
"""


class Refus(Exception):
    pass


def need(test: bool, message: str) -> None:
    if not test:
        raise Refus(message)


def run(*args: str, timeout: int = 20, check: bool = True) -> subprocess.CompletedProcess[str]:
    p = subprocess.run(list(args), capture_output=True, text=True, timeout=timeout)
    if check and p.returncode:
        raise Refus(f"Commande impossible: {args[0]} (code {p.returncode})")
    return p


def docker(*args: str, timeout: int = 25, check: bool = True) -> subprocess.CompletedProcess[str]:
    return run("docker", *args, timeout=timeout, check=check)


def container(name: str) -> dict:
    response = docker("inspect", "--type", "container", name, "--format", "{{json .}}")
    data = json.loads(response.stdout)
    need(data.get("Name") == "/" + name, "Conteneur inattendu: " + name)
    return data


def validate_private_ip(ip: str) -> ipaddress.IPv4Address:
    try:
        value = ipaddress.ip_address(ip)
    except ValueError as exc:
        raise Refus("Adresse IP incorrecte") from exc
    need(isinstance(value, ipaddress.IPv4Address)
         and any(value in allowed for allowed in RFC1918),
         "Une IPv4 LAN privée non-loopback est requise")
    return value


def validate_lan(ip: str, cidr: str) -> ipaddress.IPv4Network:
    addr = validate_private_ip(ip)
    try:
        network = ipaddress.ip_network(cidr, strict=True)
    except ValueError as exc:
        raise Refus("CIDR incorrect ou non canonique") from exc
    need(isinstance(network, ipaddress.IPv4Network)
         and any(network.subnet_of(allowed) for allowed in RFC1918),
         "Seul un sous-réseau IPv4 RFC1918 est autorisé")
    need(addr in network, "L'IP du serveur n'appartient pas au LAN autorisé")
    need(network.prefixlen >= 24, "CIDR trop large: ne pas autoriser plus qu'un /24")
    return network


def conf_for(ip: str, cidr: str, port: int) -> str:
    network = validate_lan(ip, cidr)
    need(1024 <= port <= 65535 and port not in RESERVED_PORTS,
         "Port invalide ou réservé à un service W3D")
    return NGINX_CONF.replace("__LAN_CIDR__", str(network)).replace("__PORT__", str(port))


def certificate_matches(cert: Path, ip: str) -> None:
    data = run("openssl", "x509", "-in", str(cert), "-noout", "-ext", "subjectAltName").stdout
    need(re.search(r"(?:^|\s|,)IP Address:" + re.escape(ip) + r"(?=$|\s|,)", data) is not None,
         "Le certificat n'inclut pas l'IPv4 du serveur dans ses SAN")


def auth_preflight() -> None:
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open("http://127.0.0.1:19444/api/v1/auth/status", timeout=8) as resp:
            raw = resp.read(2049)
            need(len(raw) <= 2048, "Réponse Bambuddy trop longue")
            status = json.loads(raw)
    except (urllib.error.URLError, ValueError) as exc:
        raise Refus("Bambuddy ne répond pas à l'état d'authentification") from exc
    need(status.get("auth_enabled") is True and status.get("requires_setup") is False,
         "STOP: authentification Bambuddy désactivée ou configuration inachevée")
    # Do not expose an inventory if an anonymous request succeeds.
    try:
        with opener.open("http://127.0.0.1:19444/api/v1/inventory/spools", timeout=8) as resp:
            raise Refus(f"STOP: inventaire accessible sans compte ({resp.status})")
    except urllib.error.HTTPError as exc:
        need(exc.code in (401, 403),
             f"STOP: protection d'inventaire non confirmée (HTTP {exc.code})")
    except urllib.error.URLError as exc:
        raise Refus("STOP: sonde inventaire Bambuddy indisponible") from exc


def docker_preflight() -> None:
    gateway = container(GATEWAY_NAME)
    bambuddy = container(BAMBUDDY_NAME)
    for obj, service in ((gateway, "gateway"), (bambuddy, "bambuddy")):
        labels = (obj.get("Config") or {}).get("Labels") or {}
        need(labels.get("com.docker.compose.project") == "wylyn3d" and
             labels.get("com.docker.compose.service") == service,
             "Conteneur non associé à l'installation C5.1")
        need((obj.get("State") or {}).get("Running") is True,
             "Service arrêté: " + service)
        networks = (obj.get("NetworkSettings") or {}).get("Networks") or {}
        need(DOCKER_NETWORK in networks, "Conteneur hors réseau privé W3D")
    need(((bambuddy.get("State") or {}).get("Health") or {}).get("Status") == "healthy",
         "Bambuddy non sain")
    tag = json.loads(docker("image", "inspect", NGINX_IMAGE, "--format", "{{json .}}").stdout)
    need(tag.get("Id") == gateway.get("Image"),
         "Image Nginx locale différente du Gateway validé")


def port_check(ip: str, port: int) -> None:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        try:
            sock.bind((ip, port))
        except OSError as exc:
            raise Refus("Port Bambuddy LAN déjà utilisé") from exc


def mounts(path: Path, cert: Path, key: Path) -> list[str]:
    return [
        "--mount", f"type=bind,src={path / 'default.conf'},dst=/etc/nginx/conf.d/default.conf,readonly",
        "--mount", f"type=bind,src={cert},dst=/etc/nginx/tls/server.crt,readonly",
        "--mount", f"type=bind,src={key},dst=/etc/nginx/tls/server.key,readonly",
    ]


def preflight(args: argparse.Namespace) -> tuple[Path, Path, Path]:
    conf_for(args.bind_ip, args.lan_cidr, args.port)
    ips = json.loads(run("ip", "-j", "-4", "address", "show").stdout)
    need(any(item.get("local") == args.bind_ip
             for interface in ips for item in interface.get("addr_info", [])),
         "L'IPv4 choisie n'appartient pas au N150")
    root = args.runtime.expanduser().resolve(strict=True)
    need(root.is_dir() and (root / "metadata.json").is_file(), "Runtime C5.1 introuvable")
    meta = json.loads((root / "metadata.json").read_text("utf-8"))
    need(meta.get("bind_ip") == args.bind_ip and meta.get("project") == "wylyn3d",
         "Runtime C5.1 différent de l'IP demandée")
    cert, key = root / "secrets/tls/server.crt", root / "secrets/tls/server.key"
    need(cert.is_file() and key.is_file() and not cert.is_symlink() and not key.is_symlink(),
         "Certificat / clé C5.1 manquants ou liens symboliques")
    certificate_matches(cert, args.bind_ip)
    docker_preflight()
    auth_preflight()
    proxy = docker("inspect", "--type", "container", PROXY_NAME, check=False)
    need(proxy.returncode != 0, "Proxy déjà présent : NE PAS réinstaller ni écraser")
    port_check(args.bind_ip, args.port)
    dest = Path.home() / "w3d-bambuddy-lan-proxy"
    need(not dest.exists() and not dest.is_symlink(),
         "Dossier proxy déjà existant : NE PAS écraser")
    return cert, key, dest


def install(args: argparse.Namespace) -> None:
    need(args.confirm_install is True, "Confirmation --confirm-install requise")
    cert, key, dest = preflight(args)
    conf = conf_for(args.bind_ip, args.lan_cidr, args.port)
    old_umask = os.umask(0o077)
    try:
        dest.mkdir(mode=0o700)
        with (dest / "default.conf").open("x", encoding="utf-8") as stream:
            stream.write(conf)
    finally:
        os.umask(old_umask)
    volume_args = mounts(dest, cert, key)
    docker("run", "--rm", "--pull", "never", "--network", DOCKER_NETWORK,
           *volume_args, NGINX_IMAGE, "nginx", "-t", timeout=45)
    docker("run", "-d", "--pull", "never", "--name", PROXY_NAME,
           "--restart", "unless-stopped", "--network", DOCKER_NETWORK,
           "--security-opt", "no-new-privileges", "--pids-limit", "100",
           "--memory", "128m", "-p", f"{args.bind_ip}:{args.port}:443",
           *volume_args, NGINX_IMAGE, timeout=60)
    print("PROXY_CREATED - verify separately; no C5.1 service restarted")
    print("LOCAL_URL=https://" + args.bind_ip + ":" + str(args.port))
    print("TLS_NOTICE=self-signed certificate requires browser trust setup")


def status(_: argparse.Namespace) -> None:
    entry = docker("ps", "-a", "--filter", f"name=^{PROXY_NAME}$",
                   "--format", "{{.Names}} {{.Status}} {{.Ports}}", check=False)
    print(entry.stdout.strip() or "PROXY_ABSENT")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    for op in ("check", "install"):
        cmd = sub.add_parser(op)
        cmd.add_argument("--bind-ip", required=True)
        cmd.add_argument("--lan-cidr", required=True)
        cmd.add_argument("--port", type=int, default=DEFAULT_PORT)
        cmd.add_argument("--runtime", type=Path, default=Path.home() / "wylyn3d-installation")
        if op == "install":
            cmd.add_argument("--confirm-install", action="store_true")
    sub.add_parser("status")
    args = parser.parse_args()
    try:
        if args.action == "check":
            preflight(args)
            print("READ_ONLY_PREFLIGHT_OK: no modifications performed")
        elif args.action == "install":
            install(args)
        else:
            status(args)
    except (Refus, OSError, subprocess.TimeoutExpired, json.JSONDecodeError) as exc:
        print("STOP: " + str(exc), file=sys.stderr)
        sys.exit(2)


if __name__ == "__main__":
    main()
