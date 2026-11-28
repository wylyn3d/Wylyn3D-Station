"""W3 Phase 5B web/API guard. Disabled until explicit local activation.

Mode phase5b-observation is non-blocking. In enforced mode all business /api/*
requires either the station's existing bearer token or a valid HTTPS browser
session. Browser mutations additionally require per-session anti-CSRF proof.
5C will narrow the station token's permitted route scope.
"""
from __future__ import annotations

import hmac
import json
from pathlib import Path
from urllib.parse import urlsplit
from typing import Callable

from fastapi import FastAPI, Request, WebSocket
from fastapi.responses import JSONResponse
from w3_web_auth import validated_web_session
from w3_station_scope import station_route_allowed, scope_enforced, record_station_scope_denial

UNSAFE = frozenset(("POST", "PUT", "PATCH", "DELETE"))
PUBLIC = frozenset(("/api/health",))
# En cas de lecture transitoire invalide du bind-mount, ne jamais passer
# de la protection activee au mode ouvert par simple erreur de fichier.
_last_enabled = False


def enabled(config_path: Path) -> bool:
    global _last_enabled
    try:
        data = json.loads(Path(config_path).read_text(encoding="utf-8"))
        if not isinstance(data, dict):
            return _last_enabled
        _last_enabled = data.get("web_auth_api_enforcement") is True
        return _last_enabled
    except (OSError, ValueError):
        return _last_enabled


def is_public(path: str) -> bool:
    return path in PUBLIC or path.startswith('/api/auth/')


def _same_host_origin(headers) -> bool:
    """Require origin hostname match if supplied, with CSRF token as primary defense.

    Nginx historically forwards Host without the external Tailscale :18111 port;
    comparing netloc/port would reject genuine browser requests.
    """
    origin = headers.get('origin')
    if not origin:
        return True
    parsed = urlsplit(origin)
    if parsed.scheme not in ('https', 'http') or not parsed.hostname:
        return False
    try:
        host = urlsplit('//' + headers.get('host', '')).hostname
    except ValueError:
        return False
    return bool(host) and parsed.hostname.lower() == host.lower()


def websocket_allowed(ws: WebSocket, config_path: Path, db_path: Path,
                      station_auth: Callable[[str], bool]) -> bool:
    if not enabled(config_path):
        return True
    # The station bearer cannot grant access to the browser WebSocket.
    # Normal Web sessions remain unchanged.
    if station_auth(ws.headers.get('authorization', '')):
        return not scope_enforced(config_path)
    # Reject cross-origin WS attempts; browsers send Origin for websocket.
    if not _same_host_origin(ws.headers):
        return False
    return validated_web_session(config_path, db_path, ws.cookies) is not None


def install_web_guard(app: FastAPI, config_path: Path, db_path: Path,
                      station_auth: Callable[[str], bool]) -> None:
    @app.middleware('http')
    async def _web_guard(request: Request, call_next):
        path = request.url.path
        if not enabled(config_path) or not path.startswith('/api/'):
            return await call_next(request)
        station_identity = station_auth(request.headers.get('authorization', ''))
        # W3_P21C_STATION_SCOPE_BEGIN
        # W3_P21D_SCOPE: ONLY preparation, status and first U177 weighing.
        station_prepare = (
            (request.method == 'POST' and path == '/api/station/spools/prepare')
            or (request.method == 'GET' and path == '/api/station/spools/prepared')
            or (request.method == 'POST' and path == '/api/station/spools/weigh')
        )
        if station_prepare:
            if not station_identity:
                return JSONResponse(
                    {'detail': 'Jeton Station requis.'},
                    status_code=401,
                    headers={'Cache-Control': 'no-store'},
                )
            # Ne pas accepter de scope injecte par le client : cette preuve
            # est uniquement creee ici apres verification station_auth().
            request.scope['w3_p21c_station_authenticated'] = True
        # W3_P21C_STATION_SCOPE_END
        # Verify scope even on public API-auth URLs, except the station's own
        # three token-checked diagnostics. Otherwise a station bearer must not
        # unlock any Web account endpoint or newly-added /api/auth/* route.
        station_diagnostics = (
            request.method == 'GET' and path in {
                '/api/auth/station/check',
                '/api/auth/station/metrics',
                '/api/auth/station/scope-report',
            }
        )
        if (station_identity and scope_enforced(config_path)
                and not station_diagnostics
                and not station_prepare
                and not station_route_allowed(request.method, path)):
            record_station_scope_denial()
            return JSONResponse(
                {'detail': 'Jeton station non autorise sur cette route.'},
                status_code=403,
                headers={'Cache-Control': 'no-store'},
            )
        # C2.3: first pairing cannot pass the UI connection test with a legacy
        # Station bearer. Return only a public bootstrap signal for this one
        # read-only GET. Never expose the real capabilities or business data.
        # Authenticated stations and HTTPS Web sessions retain the full API.
        if (request.method == 'GET'
                and path == '/api/station/nfc/capabilities'
                and not station_identity
                and validated_web_session(config_path, db_path, request.cookies) is None):
            return JSONResponse({'pairing_required': True}, status_code=200,
                                headers={'Cache-Control': 'no-store'})
        if is_public(path):
            return await call_next(request)
        if station_identity:
            return await call_next(request)
        session = validated_web_session(config_path, db_path, request.cookies)
        if session is None:
            return JSONResponse({'detail':'Connexion Web necessaire (HTTPS, onglet Reglages).'},
                                status_code=401, headers={'Cache-Control':'no-store'})
        if request.method in UNSAFE:
            supplied = request.headers.get('x-w3-csrf', '')
            if not supplied or not hmac.compare_digest(supplied, session['csrf']):
                return JSONResponse({'detail':'Jeton de confirmation Web manquant ou incorrect.'},
                                    status_code=403, headers={'Cache-Control':'no-store'})
            if not _same_host_origin(request.headers):
                return JSONResponse({'detail':'Origine Web refusee.'},
                                    status_code=403, headers={'Cache-Control':'no-store'})
        return await call_next(request)
