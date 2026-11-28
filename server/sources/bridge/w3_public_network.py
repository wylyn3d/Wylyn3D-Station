"""Validation des adresses publiques de la station. Aucune valeur personnelle integree."""
import os
from urllib.parse import urlsplit

def required_url(name):
    val=os.getenv(name, '').strip().rstrip('/')
    if not val:
        raise RuntimeError('Configuration manquante: '+name)
    p=urlsplit(val)
    if p.scheme not in ('http','https') or not p.hostname or p.username or p.password or p.query or p.fragment or p.path or p.port is None:
        raise RuntimeError('URL de configuration invalide: '+name)
    return val

def required_host(name):
    val=os.getenv(name,'').strip()
    if not val or len(val)>253 or not all(c.isalnum() or c in '.-' for c in val) or val[0] in '.-' or val[-1] in '.-':
        raise RuntimeError('Nom d hote requis/invalide: '+name)
    return val
