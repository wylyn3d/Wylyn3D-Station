"""R15 experimental integration: ONLY untagged/unweighed public quick-create.

Disabled unless WYLYN_R15_CREATE_GUARD=private-lab-only is explicitly set.
No migration or production rollout; no synthetic NFC/weight operations.
"""
from __future__ import annotations

import hashlib
import hmac
import json
import re
import sqlite3
from pathlib import Path
from urllib.parse import urlsplit
from typing import Any, Awaitable, Callable

from fastapi import HTTPException, Request
from w3_create_intent_flow import guarded_create_untagged
from w3_create_intent_guard import IntentConflict, IntentLedger, IntentError
from w3_web_auth import validated_web_session

KEY_RE = re.compile(r"[0-9a-f]{32}\Z")
LAB_FLAG = "private-lab-only"


def verify_lab_gate(config: dict[str, Any], bambuddy_url: str, printer_id: int) -> None:
    """Require exact isolated R4 settings, including absence of Station auth reuse."""
    if printer_id != -1 or bambuddy_url != "http://bambuddy:8000":
        raise RuntimeError("R15 lab gate: unexpected printer or Bambuddy target")
    if config.get("web_auth_api_enforcement") is not True:
        raise RuntimeError("R15 lab gate: Web enforcement missing")
    if config.get("station_token_scope_enforcement") is not True:
        raise RuntimeError("R15 lab gate: Station scope not enforced")
    if config.get("legacy_station_token_enabled") is not False:
        raise RuntimeError("R15 lab gate: legacy Station token not disabled")
    auth = config.get("web_auth")
    if not isinstance(auth, dict) or auth.get("version") != 1 or not auth.get("epoch"):
        raise RuntimeError("R15 lab gate: admin identity not configured")


def _trusted_web_principal(request: Request, config_path: Path, db_path: Path) -> str:
    """Derive identity from server-validated cookie, never client-controlled ID."""
    if request.headers.get("authorization"):
        raise HTTPException(403, "R15: bearer/Station authentication cannot create")
    if request.headers.get("x-forwarded-proto") != "https":
        raise HTTPException(403, "R15: trusted HTTPS proxy required")
    try:
        config = json.loads(config_path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise HTTPException(503, "R15: auth configuration unavailable") from exc
    # Security configuration is rechecked per request in case of runtime drift.
    verify_lab_gate(config, str(config.get("bambuddy_url", "")), int(config.get("printer_id", 0)))
    session = validated_web_session(config_path, db_path, request.cookies)
    if session is None:
        raise HTTPException(401, "R15: authenticated Web session required")
    supplied = request.headers.get("x-w3-csrf", "")
    if not supplied or not hmac.compare_digest(supplied, session["csrf"]):
        raise HTTPException(403, "R15: valid CSRF required")
    origin = request.headers.get("origin")
    if origin:
        parsed = urlsplit(origin)
        try:
            host = urlsplit("//" + request.headers.get("host", "")).hostname
        except ValueError:
            host = None
        if parsed.scheme != "https" or not host or parsed.hostname != host.lower():
            raise HTTPException(403, "R15: cross-origin request rejected")
    # Bind to verified admin account/epoch, not cookie or user-supplied header.
    canonical = json.dumps({"type": "web_admin", "username": session["username"],
                            "epoch": config["web_auth"]["epoch"]},
                           sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(canonical.encode("utf-8")).hexdigest()


def validate_create_request(request: Request, payload: Any, config_path: Path,
                            db_path: Path) -> tuple[str, str]:
    """Validate all admission preconditions before a remote payload is built."""
    if request is None or request.url.path != "/api/spools/quick-create" or request.method != "POST":
        raise HTTPException(403, "R15: internal/legacy create routes disabled")
    if (payload.use_station_weight is not False
        or payload.gross_weight_g is not None
        or payload.associate_detected_tags is not False
        or payload.queue_nfc_write is not False
        or payload.tag_type != "NTAG215"):
        raise HTTPException(422, "R15: only creates without NFC/scale are supported")
    if request.headers.get("x-w3-create-key", "") == "":
        raise HTTPException(428, "R15: X-W3-Create-Key required (32 lowercase hex)")
    key = request.headers["x-w3-create-key"]
    if KEY_RE.fullmatch(key) is None:
        raise HTTPException(422, "R15: malformed create key")
    return key, _trusted_web_principal(request, config_path, db_path)


async def execute_guarded_create(*, ledger: IntentLedger, key: str, principal_hash: str,
        outgoing_payload: dict[str, Any],
        send_once: Callable[[dict[str, Any]], Awaitable[Any]],
        get_spool: Callable[[int], Awaitable[Any]]) -> dict[str, Any]:
    """Commit an intent before POST; never retry a send or delete an ambiguous spool."""
    try:
        outcome = await guarded_create_untagged(
            ledger=ledger, idempotency_key=key, principal_hash=principal_hash,
            outgoing_payload=outgoing_payload, send_once=send_once)
    except IntentConflict as exc:
        raise HTTPException(409, "R15: key bound to another payload/principal") from exc
    except (IntentError, OSError, sqlite3.Error) as exc:
        raise HTTPException(503, "R15: durable journal unavailable, no retry allowed") from exc
    if outcome.decision.startswith("blocked_") or outcome.decision == "needs_review":
        raise HTTPException(409, "R15: ambiguous create blocked; operator review required")
    spool_id = outcome.spool_id
    if spool_id is None or spool_id <= 0:
        raise HTTPException(503, "R15: confirmed spool identifier unavailable")
    try:
        spool = await get_spool(spool_id)
        if (not isinstance(spool, dict) or spool.get("id") != spool_id
                or spool.get("tag_uid") not in (None, "")):
            raise ValueError("Remote spool missing or inconsistent")
    except Exception as exc:
        # Journal remains 'confirmed'; do not repeat POST even on a GET failure.
        raise HTTPException(502, f"R15: confirmed spool #{spool_id}; readback unavailable; NO RETRY") from exc
    return {"decision": outcome.decision, "spool_id": spool_id, "spool": spool}
