"""W3 Phase 5D-A: browser-approved, device-generated station credentials.

The station keeps its own 256-bit random bearer; an unauthenticated offer carries
ONLY SHA-256(bearer) and a temporary 8-digit physical display code. A logged-in
Web admin approves that code. The original station token in config.json remains
valid for backwards compatibility.

Not a substitute for TLS on the ESP32->Bridge link after pairing. Keep LAN and
private Tailscale restrictions until the HTTPS transport has been implemented.
"""
from __future__ import annotations

import hashlib
import hmac
import re
import sqlite3
import threading
import time
from contextlib import contextmanager
from pathlib import Path

from fastapi import FastAPI, HTTPException, Request
from fastapi.responses import JSONResponse
from pydantic import BaseModel, Field
from w3_web_auth import validated_web_session
from w3_web_guard import _same_host_origin

CODE_RE = re.compile(r"[0-9]{8}\Z")
DIGEST_RE = re.compile(r"[a-f0-9]{64}\Z")
OFFER_TTL_SEC = 300
MAX_PENDING_OFFERS = 8
MAX_OFFERS_PER_FIVE_MINUTES = 16
MAX_APPROVAL_ATTEMPTS_FIFTEEN_MINUTES = 15

_lock = threading.Lock()
_recent_offers: list[float] = []
_recent_approvals: list[float] = []


@contextmanager
def _db(db_path: Path):
    con = sqlite3.connect(str(db_path), timeout=2)
    con.execute('PRAGMA busy_timeout = 2000')
    try:
        with con:
            yield con
    finally:
        con.close()


def setup_db(db_path: Path) -> None:
    Path(db_path).parent.mkdir(parents=True, exist_ok=True)
    with _db(db_path) as con:
        con.execute('''CREATE TABLE IF NOT EXISTS w3_station_tokens (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            token_digest TEXT UNIQUE NOT NULL,
            name TEXT NOT NULL,
            created_at INTEGER NOT NULL,
            revoked_at INTEGER
        )''')
        con.execute('''CREATE TABLE IF NOT EXISTS w3_station_pair_offers (
            code_hash TEXT PRIMARY KEY,
            token_digest TEXT NOT NULL,
            proposed_name TEXT NOT NULL,
            expires_at INTEGER NOT NULL,
            approved_at INTEGER
        )''')
        # Migration des installations en Phase 5D-A, sans perte de station.
        cols = [r[1] for r in con.execute('PRAGMA table_info(w3_station_pair_offers)').fetchall()]
        if 'approved_at' not in cols:
            con.execute('ALTER TABLE w3_station_pair_offers ADD COLUMN approved_at INTEGER')
        con.execute('CREATE INDEX IF NOT EXISTS w3_station_pair_offers_exp ON w3_station_pair_offers(expires_at)')
        # 5D-C: dernière activité d'une station autorisée. Aucune clé en clair.
        station_cols = {r[1] for r in con.execute('PRAGMA table_info(w3_station_tokens)').fetchall()}
        if 'last_seen_at' not in station_cols:
            con.execute('ALTER TABLE w3_station_tokens ADD COLUMN last_seen_at INTEGER')


def accepted_station_digest(db_path: Path, digest: str) -> bool:
    """Allow a paired station, immediately reflecting administrator revocation.

    This function must only be called *after* verifying a genuine 64-hex bearer
    and computing its SHA-256 digest. Never accept a submitted digest as a token.
    """
    if not DIGEST_RE.fullmatch(digest):
        return False
    try:
        with _db(db_path) as con:
            row = con.execute('SELECT 1 FROM w3_station_tokens WHERE token_digest=? AND revoked_at IS NULL', (digest,)).fetchone()
        return row is not None
    except (sqlite3.Error, OSError):
        return False


# Écriture SQLite espacée pour ne pas solliciter inutilement le SSD du N150.
# La mesure est indicative et ne modifie jamais la décision d'authentification.
_activity_lock = threading.Lock()
_activity_last_write: dict[str, float] = {}

def record_station_activity(db_path: Path, digest: str) -> None:
    if not DIGEST_RE.fullmatch(digest):
        return
    now_mono = time.monotonic()
    with _activity_lock:
        if now_mono - _activity_last_write.get(digest, -1000.0) < 12:
            return
        if len(_activity_last_write) > 128:
            _activity_last_write.clear()
        _activity_last_write[digest] = now_mono
    try:
        with _db(db_path) as con:
            con.execute('UPDATE w3_station_tokens SET last_seen_at=? WHERE token_digest=? AND revoked_at IS NULL',
                        (int(time.time()), digest))
    except (sqlite3.Error, OSError):
        with _activity_lock:
            _activity_last_write.pop(digest, None)


def _hash_code(code: str) -> str:
    return hashlib.sha256(('w3-pair-v1:' + code).encode('ascii')).hexdigest()


def _rate_ok(bucket: list[float], window_sec: int, limit: int) -> bool:
    now = time.monotonic()
    with _lock:
        bucket[:] = [v for v in bucket if now - v < window_sec]
        if len(bucket) >= limit:
            return False
        bucket.append(now)
        return True


def _reply(obj: dict, status: int = 200) -> JSONResponse:
    r = JSONResponse(obj, status_code=status)
    r.headers['Cache-Control'] = 'no-store'
    return r


def _require_admin(request: Request, config_path: Path, db_path: Path, mutation: bool = False) -> dict:
    session = validated_web_session(config_path, db_path, request.cookies)
    if session is None:
        raise HTTPException(status_code=401, detail='Connexion administrateur requise')
    if mutation:
        supplied = request.headers.get('x-w3-csrf', '')
        if not supplied or not hmac.compare_digest(session['csrf'], supplied):
            raise HTTPException(status_code=403, detail='Confirmation CSRF manquante')
        if not _same_host_origin(request.headers):
            raise HTTPException(status_code=403, detail='Origine refusee')
    return session


class DeviceOffer(BaseModel):
    code: str = Field(min_length=8, max_length=8)
    token_sha256: str = Field(min_length=64, max_length=64)
    name: str = Field(default='Waveshare', max_length=48)


class ApproveOffer(BaseModel):
    code: str = Field(min_length=8, max_length=8)
    name: str = Field(default='', max_length=48)


def install_pairing(app: FastAPI, config_path: Path, db_path: Path) -> None:
    config_path, db_path = Path(config_path), Path(db_path)

    @app.on_event('startup')
    async def _pairing_setup():
        setup_db(db_path)

    @app.post('/api/auth/station/pair/offer', include_in_schema=False)
    async def pairing_offer(data: DeviceOffer):
        """Unauthenticated provisional offer, with no bearer secret in the body.

        A physical device must display the code itself. Sending an offer never
        creates a privileged station; only explicit Web admin approval does.
        """
        code, digest = data.code, data.token_sha256.lower()
        if not CODE_RE.fullmatch(code) or not DIGEST_RE.fullmatch(digest):
            raise HTTPException(status_code=422, detail='Format d appairage invalide')
        if not _rate_ok(_recent_offers, 300, MAX_OFFERS_PER_FIVE_MINUTES):
            raise HTTPException(status_code=429, detail='Trop de demandes d appairage')
        name = data.name.strip()[:48] or 'Waveshare'
        # Ensure the name is printable and cannot inject HTML/log delimiters.
        name = ''.join(c for c in name if c.isprintable() and c not in '<>')[:48] or 'Waveshare'
        now = int(time.time())
        try:
            with _db(db_path) as con:
                con.execute('DELETE FROM w3_station_pair_offers WHERE expires_at <= ?', (now,))
                existing = con.execute('SELECT token_digest FROM w3_station_pair_offers WHERE code_hash=?', (_hash_code(code),)).fetchone()
                if existing:
                    if hmac.compare_digest(existing[0], digest):
                        return _reply({'offered': True, 'expires_in_sec': OFFER_TTL_SEC})
                    raise HTTPException(status_code=409, detail='Code deja utilise')
                count = con.execute('SELECT COUNT(*) FROM w3_station_pair_offers').fetchone()[0]
                if count >= MAX_PENDING_OFFERS:
                    raise HTTPException(status_code=429, detail='Trop de stations en attente')
                con.execute('INSERT INTO w3_station_pair_offers (code_hash,token_digest,proposed_name,expires_at) VALUES (?,?,?,?)',
                            (_hash_code(code), digest, name, now + OFFER_TTL_SEC))
        except sqlite3.Error:
            raise HTTPException(status_code=503, detail='Association temporairement indisponible')
        return _reply({'offered': True, 'expires_in_sec': OFFER_TTL_SEC})

    @app.post('/api/auth/station/pair/status', include_in_schema=False)
    async def pairing_status(data: DeviceOffer):
        """Statut de code/empreinte, sans jamais recevoir le bearer station."""
        code, digest = data.code, data.token_sha256.lower()
        if not CODE_RE.fullmatch(code) or not DIGEST_RE.fullmatch(digest):
            raise HTTPException(status_code=422, detail='Format invalide')
        now = int(time.time())
        try:
            with _db(db_path) as con:
                row = con.execute(
                    'SELECT token_digest, expires_at, approved_at FROM w3_station_pair_offers WHERE code_hash=?',
                    (_hash_code(code),)
                ).fetchone()
        except sqlite3.Error:
            raise HTTPException(status_code=503, detail='Association indisponible')
        if not row or row[1] <= now or not hmac.compare_digest(row[0], digest):
            raise HTTPException(status_code=404, detail='Code inconnu ou expire')
        paired = row[2] is not None and accepted_station_digest(db_path, digest)
        return _reply({'paired': paired, 'expires_in_sec': max(0, row[1] - now)})

    @app.get('/api/auth/web/stations', include_in_schema=False)
    async def list_stations(request: Request):
        _require_admin(request, config_path, db_path)
        with _db(db_path) as con:
            rows = con.execute('SELECT id,name,created_at,last_seen_at FROM w3_station_tokens WHERE revoked_at IS NULL ORDER BY id DESC LIMIT 50').fetchall()
        try:
            flags = __import__('json').loads(config_path.read_text(encoding='utf-8'))
            legacy_enabled = flags.get('legacy_station_token_enabled') is not False
        except (OSError, ValueError, AttributeError):
            legacy_enabled = True  # Indiquer l'état prudent si lecture impossible.
        return _reply({'stations': [
                          {'id': i, 'name': n, 'created_at': t, 'last_seen_at': seen}
                          for i, n, t, seen in rows
                       ], 'legacy_station': legacy_enabled,
                       'note': 'Une station n est dite active que si son nouveau jeton a ete utilise.'})

    @app.post('/api/auth/web/station-pair/approve', include_in_schema=False)
    async def approve_station(request: Request, data: ApproveOffer):
        _require_admin(request, config_path, db_path, mutation=True)
        if not CODE_RE.fullmatch(data.code):
            raise HTTPException(status_code=422, detail='Saisir les 8 chiffres affiches sur la station')
        if not _rate_ok(_recent_approvals, 900, MAX_APPROVAL_ATTEMPTS_FIFTEEN_MINUTES):
            raise HTTPException(status_code=429, detail='Trop de tentatives, patienter 15 minutes')
        now = int(time.time())
        key = _hash_code(data.code)
        try:
            with _db(db_path) as con:
                con.execute('BEGIN IMMEDIATE')
                con.execute('DELETE FROM w3_station_pair_offers WHERE expires_at <= ?', (now,))
                offer = con.execute('SELECT token_digest, proposed_name, approved_at FROM w3_station_pair_offers WHERE code_hash=?', (key,)).fetchone()
                if not offer:
                    raise HTTPException(status_code=404, detail='Code inconnu ou expire')
                if offer[2] is not None:
                    raise HTTPException(status_code=409, detail='Code deja autorise')
                label = (data.name.strip() or offer[1])[:48]
                label = ''.join(c for c in label if c.isprintable() and c not in '<>')[:48] or 'Waveshare'
                con.execute('''INSERT INTO w3_station_tokens (token_digest,name,created_at,revoked_at) VALUES (?,?,?,NULL)
                    ON CONFLICT(token_digest) DO UPDATE SET name=excluded.name, revoked_at=NULL''', (offer[0], label, now))
                row = con.execute('SELECT id FROM w3_station_tokens WHERE token_digest=?', (offer[0],)).fetchone()
                # Recu temporaire : l'ESP32 lit son statut sans envoyer son bearer.
                con.execute('UPDATE w3_station_pair_offers SET approved_at=? WHERE code_hash=? AND token_digest=?',
                            (now, key, offer[0]))
        except sqlite3.Error:
            raise HTTPException(status_code=503, detail='Association temporairement indisponible')
        return _reply({'paired': True, 'id': row[0], 'name': label})

    @app.post('/api/auth/web/stations/{station_id}/revoke', include_in_schema=False)
    async def revoke_station(station_id: int, request: Request):
        _require_admin(request, config_path, db_path, mutation=True)
        if station_id <= 0:
            raise HTTPException(status_code=404, detail='Station inconnue')
        now = int(time.time())
        with _db(db_path) as con:
            cur = con.execute('UPDATE w3_station_tokens SET revoked_at=? WHERE id=? AND revoked_at IS NULL', (now, station_id))
        if cur.rowcount != 1:
            raise HTTPException(status_code=404, detail='Station inconnue')
        return _reply({'revoked': True})
