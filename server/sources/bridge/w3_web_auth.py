"""W3 Phase 5A: isolated browser session login, in compatibility mode.

Only the four /api/auth/web/* endpoints consult these sessions in 5A.
Existing station/makerworld/NFC/business APIs are intentionally unaffected.
"""
from __future__ import annotations

import hashlib
import hmac
import json
import secrets
import sqlite3
import threading
import time
from pathlib import Path
from urllib.parse import urlsplit

from fastapi import FastAPI, HTTPException, Request
from fastapi.responses import JSONResponse
from pydantic import BaseModel, Field

COOKIE = "w3_web_session"
SESSION_SECONDS = 7 * 24 * 3600
SESSION_ALLOWED_DAYS = frozenset((1, 7, 30))
FAIL_WINDOW = 10 * 60
MAX_FAILED_LOGINS = 8
# Test paths use separate sqlite DB_PATH, never config.json from the host.


class LoginBody(BaseModel):
    username: str = Field(min_length=1, max_length=60)
    password: str = Field(min_length=1, max_length=256)
    duration_days: int = Field(default=7, ge=1, le=30)


def _read_auth(config_path: Path) -> dict:
    try:
        payload = json.loads(config_path.read_text(encoding="utf-8"))
        auth = payload.get("web_auth")
        if isinstance(auth, dict) and auth.get("version") == 1:
            return auth
    except (OSError, ValueError):
        pass
    return {}


def verify_password(password: str, auth: dict) -> bool:
    """PBKDF2 with a per-installation salt; constant-time verification."""
    try:
        if auth.get("algorithm") != "pbkdf2-sha256":
            return False
        iterations = int(auth.get("iterations", 0))
        if not 300_000 <= iterations <= 1_500_000:
            return False
        salt = bytes.fromhex(str(auth["salt_hex"]))
        saved = bytes.fromhex(str(auth["password_hash_hex"]))
        if len(salt) != 16 or len(saved) != 32:
            return False
        derived = hashlib.pbkdf2_hmac("sha256", password.encode("utf-8"), salt, iterations, 32)
        return hmac.compare_digest(saved, derived)
    except (ValueError, TypeError, KeyError, UnicodeError):
        return False


def install_web_auth(app: FastAPI, config_path: Path, db_path: Path) -> None:
    """Register the 5A endpoints. No middleware and no business API enforcement."""
    config_path = Path(config_path)
    db_path = Path(db_path)
    failed_logins: list[float] = []
    failure_lock = threading.Lock()

    def connect():
        return sqlite3.connect(str(db_path), timeout=5)

    @app.on_event("startup")
    async def _w3_web_sessions_setup():
        # Existing Bridge DB is already expected to have a persistent /data mount.
        db_path.parent.mkdir(parents=True, exist_ok=True)
        with connect() as db:
            db.execute("""CREATE TABLE IF NOT EXISTS w3_web_auth_sessions (
                session_hash TEXT PRIMARY KEY,
                admin_epoch TEXT NOT NULL,
                csrf_token TEXT NOT NULL,
                expires_at INTEGER NOT NULL,
                created_at INTEGER NOT NULL
            )""")
            db.execute("CREATE INDEX IF NOT EXISTS idx_w3_web_auth_expiry ON w3_web_auth_sessions(expires_at)")

    def current_session(request: Request, auth: dict) -> dict | None:
        value = request.cookies.get(COOKIE, "")
        if not auth or not value or len(value) != 64:
            return None
        if any(ch not in "0123456789abcdef" for ch in value):
            return None
        token_digest = hashlib.sha256(value.encode("ascii")).hexdigest()
        try:
            with connect() as db:
                row = db.execute(
                    "SELECT admin_epoch, csrf_token, expires_at FROM w3_web_auth_sessions WHERE session_hash=?",
                    (token_digest,)
                ).fetchone()
        except sqlite3.Error:
            return None
        if not row or row[2] <= int(time.time()) or not hmac.compare_digest(str(row[0]), str(auth.get("epoch", ""))):
            return None
        return {"username": str(auth.get("username", "admin")), "csrf": str(row[1]), "expires_at": int(row[2])}

    def reply(payload: dict, status_code: int = 200) -> JSONResponse:
        response = JSONResponse(payload, status_code=status_code)
        response.headers["Cache-Control"] = "no-store"
        response.headers["Pragma"] = "no-cache"
        return response

    def login_origin_ok(request: Request) -> bool:
        # Require a browser-origin match when Origin is supplied. Host may
        # omit port behind legacy nginx's proxy_set_header Host $host.
        origin = request.headers.get("origin")
        if not origin:
            # Non-browser clients may omit Origin (phase 5B will add CSRF checks
            # on every state-changing business API).
            return True
        parsed = urlsplit(origin)
        if parsed.scheme not in ("https", "http") or not parsed.hostname:
            return False
        forwarded_host = request.headers.get("host", "")
        try:
            return parsed.hostname.lower() == urlsplit("//" + forwarded_host).hostname.lower()
        except (ValueError, AttributeError):
            return False

    @app.get("/api/auth/web/status", include_in_schema=False)
    async def w3_web_status(request: Request):
        auth = _read_auth(config_path)
        active = current_session(request, auth)
        return reply({
            "configured": bool(auth),
            "authenticated": bool(active),
            "username": active["username"] if active else None,
            "csrf": active["csrf"] if active else None,
            "expires_at": active["expires_at"] if active else None,
            "session_duration_options_days": [1, 7, 30],
            "mode": "phase5b-enforced" if _web_guard_active(config_path) else "phase5b-observation",
            "business_apis_protected": _web_guard_active(config_path),
        })

    @app.post("/api/auth/web/login", include_in_schema=False)
    async def w3_web_login(request: Request, payload: LoginBody):
        if not login_origin_ok(request):
            raise HTTPException(status_code=403, detail="Origine de connexion refusee")
        now = time.monotonic()
        with failure_lock:
            failed_logins[:] = [t for t in failed_logins if now - t < FAIL_WINDOW]
            if len(failed_logins) >= MAX_FAILED_LOGINS:
                raise HTTPException(status_code=429, detail="Trop de tentatives; patienter 10 minutes")
        auth = _read_auth(config_path)
        if not auth:
            raise HTTPException(status_code=503, detail="Compte administrateur non configure sur le N150")
        expected_user = str(auth.get("username", "admin"))
        # Password check runs even if the username does not match, to avoid
        # leaking valid account names via response time.
        password_ok = verify_password(payload.password, auth)
        user_ok = hmac.compare_digest(payload.username, expected_user)
        if not (password_ok and user_ok):
            with failure_lock:
                failed_logins.append(time.monotonic())
            raise HTTPException(status_code=401, detail="Identifiants incorrects")
        with failure_lock:
            failed_logins.clear()
        token = secrets.token_hex(32)
        csrf = secrets.token_hex(24)
        if payload.duration_days not in SESSION_ALLOWED_DAYS:
            raise HTTPException(status_code=422, detail="Duree de session non autorisee")
        ttl_seconds = payload.duration_days * 24 * 3600
        issued = int(time.time())
        expiry = issued + ttl_seconds
        digest = hashlib.sha256(token.encode("ascii")).hexdigest()
        with connect() as db:
            db.execute("DELETE FROM w3_web_auth_sessions WHERE expires_at <= ?", (issued,))
            # At most 24 sessions, to avoid unchecked storage growth.
            db.execute("""DELETE FROM w3_web_auth_sessions WHERE session_hash IN (
                SELECT session_hash FROM w3_web_auth_sessions ORDER BY created_at DESC LIMIT -1 OFFSET 23
            )""")
            db.execute("INSERT INTO w3_web_auth_sessions (session_hash,admin_epoch,csrf_token,expires_at,created_at) VALUES (?,?,?,?,?)",
                       (digest, str(auth["epoch"]), csrf, expiry, issued))
        response = reply({"authenticated": True, "username": expected_user, "mode": "phase5b", "csrf": csrf})
        response.set_cookie(COOKIE, token, max_age=ttl_seconds, httponly=True,
                            secure=True, samesite="strict", path="/")
        return response

    @app.get("/api/auth/web/session", include_in_schema=False)
    async def w3_web_session(request: Request):
        active = current_session(request, _read_auth(config_path))
        if not active:
            raise HTTPException(status_code=401, detail="Session absente ou expiree")
        return reply({"authenticated": True, "username": active["username"], "csrf": active["csrf"]})

    @app.post("/api/auth/web/logout", include_in_schema=False)
    async def w3_web_logout(request: Request):
        if not login_origin_ok(request):
            raise HTTPException(status_code=403, detail="Origine de connexion refusee")
        active = current_session(request, _read_auth(config_path))
        if active:
            supplied = request.headers.get("x-w3-csrf", "")
            if not supplied or not hmac.compare_digest(supplied, active["csrf"]):
                raise HTTPException(status_code=403, detail="Confirmation de session manquante")
            value = request.cookies.get(COOKIE, "")
            with connect() as db:
                db.execute("DELETE FROM w3_web_auth_sessions WHERE session_hash=?", (hashlib.sha256(value.encode("ascii")).hexdigest(),))
        response = reply({"authenticated": False})
        response.delete_cookie(COOKIE, path="/", samesite="strict", secure=True, httponly=True)
        return response


# Phase 5B : verification d'une session depuis le middleware et le WebSocket.
# Ne renvoie jamais le cookie, le hash du mot de passe ou le jeton de station.
def validated_web_session(config_path: Path, db_path: Path, cookies) -> dict | None:
    auth = _read_auth(Path(config_path))
    value = cookies.get(COOKIE, "")
    if not auth or not value or len(value) != 64:
        return None
    if any(c not in "0123456789abcdef" for c in value):
        return None
    digest = hashlib.sha256(value.encode("ascii")).hexdigest()
    try:
        with sqlite3.connect(str(db_path), timeout=3) as conn:
            row = conn.execute(
                "SELECT admin_epoch, csrf_token, expires_at FROM w3_web_auth_sessions WHERE session_hash=?",
                (digest,),
            ).fetchone()
    except sqlite3.Error:
        return None
    if not row or row[2] <= int(time.time()):
        return None
    if not hmac.compare_digest(str(row[0]), str(auth.get("epoch", ""))):
        return None
    return {"username": str(auth.get("username", "admin")), "csrf": str(row[1])}


def _web_guard_active(config_path: Path) -> bool:
    try:
        data = json.loads(Path(config_path).read_text(encoding="utf8"))
        return data.get("web_auth_api_enforcement") is True
    except (OSError, ValueError):
        return False
