"""Wylyn3D real NFC demo relay.

This router deliberately does only two mutations, both explicitly requested by
the HMI after the user confirms the product:

1. create one Bambuddy spool from the real scale reading;
2. queue Bambuddy's native write_tag command for the already registered
   Wylyn3D bridge device.

The C6 remains the physical writer.  It keeps all existing NTAG215, protected
UID, occupied-tag and byte-for-byte read-back safeguards.
"""

from __future__ import annotations

import asyncio
import json
import os
import sqlite3
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

from fastapi import APIRouter, HTTPException, Query, Request
from pydantic import BaseModel, Field


router = APIRouter(prefix="/api/station/nfc/real-demo", tags=["station-real-nfc-demo"])

# Route canonique Station.
# L'ancien prefix /real-demo reste disponible temporairement
# pour compatibilite avec les firmwares deja deployes.
session_router = APIRouter(
    prefix="/api/station/nfc/session",
    tags=["station-nfc-session"],
)

CONFIG_PATH = Path(os.getenv("WYLYN_CONFIG", "/config/config.json"))
STATE_PATH = Path(os.getenv("WYLYN_REAL_NFC_STATE", "/data/real_nfc_demo_state.json"))
LOCAL_DUAL_STATUS_URL = os.getenv(
    "WYLYN_DUAL_STATUS_URL",
    "http://127.0.0.1:18110/api/nfc/dual/status",
)
# P28J_BAMBUDDY_130_R1: creation must target the heartbeat device.
DEFAULT_DEVICE_ID = os.getenv("WYLYN_SPOOLBUDDY_DEVICE_ID", "wylyn3d-station-poc").strip()
_explicit_nfc_device = os.getenv("WYLYN_NFC_DEVICE_ID", "").strip()
if not DEFAULT_DEVICE_ID or (_explicit_nfc_device and _explicit_nfc_device != DEFAULT_DEVICE_ID):
    raise RuntimeError("Configuration incoherente : WYLYN_NFC_DEVICE_ID doit correspondre a WYLYN_SPOOLBUDDY_DEVICE_ID")
HTTP_TIMEOUT_S = 8.0


def _bridge_database_candidates() -> list[Path]:
    """Return likely bridge SQLite files without ever creating a database."""

    paths: list[Path] = []
    for name in ("WYLYN_DB_PATH", "WYLYN_DB", "DATABASE_PATH"):
        value = _clean_text(os.getenv(name))
        if value:
            paths.append(Path(value))

    paths.extend(
        [
            Path("/config/wylyn3d_bridge.sqlite3"),
            Path("/data/wylyn3d_bridge.sqlite3"),
            Path("/app/wylyn3d_bridge.sqlite3"),
            Path("/app/data/wylyn3d_bridge.sqlite3"),
            Path("/config/bridge.sqlite3"),
        ]
    )

    for root in (Path("/config"), Path("/data"), Path("/app")):
        if not root.is_dir():
            continue
        for pattern in ("*.sqlite3", "*.sqlite", "*.db"):
            try:
                paths.extend(root.glob(pattern))
            except OSError:
                pass

    unique: list[Path] = []
    seen: set[str] = set()
    for path in paths:
        key = str(path)
        if key not in seen and path.is_file():
            seen.add(key)
            unique.append(path)
    return unique


def _verified_alias_sides(spool_id: int) -> set[str]:
    """Read the bridge's final aliases.

    The existing dual writer inserts the left and right aliases only after
    physical writing and byte-for-byte read-back have succeeded.  This is the
    durable completion proof used after /api/nfc/dual/status goes idle.
    """

    for path in _bridge_database_candidates():
        try:
            uri = "file:" + urllib.parse.quote(str(path)) + "?mode=ro"
            with sqlite3.connect(uri, uri=True, timeout=1.0) as connection:
                table = connection.execute(
                    "SELECT 1 FROM sqlite_master "
                    "WHERE type='table' AND name='tag_aliases'"
                ).fetchone()
                if table is None:
                    continue
                rows = connection.execute(
                    "SELECT side FROM tag_aliases WHERE spool_id = ?",
                    (spool_id,),
                ).fetchall()
        except (OSError, sqlite3.Error):
            continue

        return {
            _clean_text(row[0]).lower()
            for row in rows
            if row and _clean_text(row[0]).lower() in {"left", "right"}
        }
    return set()


class RealNfcDemoStart(BaseModel):
    confirmed: bool = False
    brand: str = Field(min_length=1, max_length=120)
    material: str = Field(min_length=1, max_length=80)
    subtype: str | None = Field(default=None, max_length=80)
    color_name: str = Field(min_length=1, max_length=120)
    color_hex: str = Field(min_length=3, max_length=16)
    core_name: str = Field(min_length=1, max_length=160)
    core_catalog_id: int = Field(gt=0)
    core_weight_g: int = Field(ge=0, le=5000)
    gross_weight_g: int = Field(gt=0, le=5000)
    nominal_weight_g: int = Field(default=1000, gt=0, le=10000)


def _clean_text(value: Any) -> str:
    return str(value or "").strip()


def _load_config() -> dict[str, Any]:
    try:
        data = json.loads(CONFIG_PATH.read_text(encoding="utf-8"))
    except FileNotFoundError as exc:
        raise HTTPException(status_code=503, detail="Configuration Wylyn3D absente.") from exc
    except (OSError, json.JSONDecodeError) as exc:
        raise HTTPException(status_code=503, detail="Configuration Wylyn3D illisible.") from exc

    base_url = _clean_text(data.get("bambuddy_url")).rstrip("/")
    api_key = _clean_text(data.get("api_key"))
    if not base_url:
        raise HTTPException(status_code=503, detail="URL Bambuddy absente de la configuration.")
    if not api_key:
        raise HTTPException(status_code=503, detail="Cle API Bambuddy absente de la configuration.")
    return {"base_url": base_url, "api_key": api_key}


def _request_json(
    method: str,
    url: str,
    *,
    payload: dict[str, Any] | None = None,
    api_key: str | None = None,
    timeout: float = HTTP_TIMEOUT_S,
    internal_auth_headers: dict[str, str] | None = None,
) -> tuple[int, Any]:
    body = None
    headers = {"Accept": "application/json"}
    if payload is not None:
        body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        headers["Content-Type"] = "application/json"
    if api_key:
        headers["X-API-Key"] = api_key
    if internal_auth_headers:
        headers.update(internal_auth_headers)

    request = urllib.request.Request(url, data=body, headers=headers, method=method)
    try:
        with urllib.request.urlopen(request, timeout=timeout) as response:
            raw = response.read().decode("utf-8", errors="replace")
            decoded = json.loads(raw) if raw.strip() else {}
            return int(response.status), decoded
    except urllib.error.HTTPError as exc:
        raw = exc.read().decode("utf-8", errors="replace")
        try:
            decoded = json.loads(raw) if raw.strip() else {}
        except json.JSONDecodeError:
            decoded = {"detail": raw.strip() or str(exc)}
        return int(exc.code), decoded
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        raise HTTPException(status_code=502, detail=f"Service indisponible : {exc}") from exc


async def _async_request_json(*args: Any, **kwargs: Any) -> tuple[int, Any]:
    return await asyncio.to_thread(_request_json, *args, **kwargs)


# W3D_NFC_AUTH_FIX1: preserve Web/Station authentication on loopback-only status reads.
async def _dual_status_authenticated(incoming_request: Request) -> tuple[int, Any]:
    parsed = urllib.parse.urlsplit(LOCAL_DUAL_STATUS_URL)
    if not (
        parsed.scheme == "http"
        and parsed.hostname == "127.0.0.1"
        and parsed.port == 18110
        and parsed.path == "/api/nfc/dual/status"
        and not parsed.username
        and not parsed.password
        and not parsed.query
        and not parsed.fragment
    ):
        raise HTTPException(status_code=503, detail="Adresse NFC interne non conforme; refus securise.")
    # Only the strict local URL above may receive incoming auth credentials.
    authorization = incoming_request.headers.get("authorization", "")
    cookie = incoming_request.headers.get("cookie", "")
    auth_headers = {}
    if authorization:
        auth_headers["Authorization"] = authorization
    if cookie:
        auth_headers["Cookie"] = cookie
    if not auth_headers:
        raise HTTPException(status_code=401, detail="Authentification Station ou Web requise.")
    return await _async_request_json(
        "GET", LOCAL_DUAL_STATUS_URL, timeout=3.0,
        internal_auth_headers=auth_headers,
    )


def _state_default() -> dict[str, Any]:
    return {
        "spool_id": 0,
        "phase": "idle",
        "pending_seen": False,
        "left_verified": False,
        "right_verified": False,
        "completed": False,
        "created_at": None,
        "updated_at": time.time(),
    }


def _load_state() -> dict[str, Any]:
    try:
        data = json.loads(STATE_PATH.read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else _state_default()
    except (FileNotFoundError, OSError, json.JSONDecodeError):
        return _state_default()


def _preflight_state_storage() -> None:
    """Fail before creating any Bambuddy spool when the NFC journal is not writable."""
    if STATE_PATH != Path("/data/real_nfc_demo_state.json"):
        raise HTTPException(status_code=503, detail="Journal NFC hors volume persistant /data.")
    if not STATE_PATH.parent.is_dir() or STATE_PATH.is_symlink():
        raise HTTPException(status_code=503, detail="Stockage NFC persistant indisponible.")
    tmp = None
    try:
        fd, tmp = tempfile.mkstemp(prefix=".p36-state-check-", dir=str(STATE_PATH.parent))
        with os.fdopen(fd, "wb") as fh:
            fh.flush()
            os.fsync(fh.fileno())
    except OSError as exc:
        raise HTTPException(status_code=503, detail="Stockage NFC non accessible en ecriture.") from exc
    finally:
        if tmp is not None:
            try:
                Path(tmp).unlink(missing_ok=True)
            except OSError as exc:
                raise HTTPException(status_code=503, detail="Nettoyage du precontrole NFC impossible.") from exc


def _save_state(state: dict[str, Any]) -> None:
    state = dict(state)
    state["updated_at"] = time.time()
    STATE_PATH.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary_name = tempfile.mkstemp(
        prefix=".real-nfc-demo-",
        suffix=".json",
        dir=str(STATE_PATH.parent),
    )
    temporary = Path(temporary_name)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as handle:
            json.dump(state, handle, ensure_ascii=False, indent=2)
            handle.flush()
            os.fsync(handle.fileno())
        temporary.replace(STATE_PATH)
    finally:
        if temporary.exists():
            temporary.unlink(missing_ok=True)


def _detail(payload: Any, fallback: str) -> str:
    if isinstance(payload, dict):
        value = payload.get("detail") or payload.get("message") or payload.get("error")
        if value:
            return _clean_text(value)
    return fallback


def _normalize_rgba(value: str) -> str:
    cleaned = value.strip().lstrip("#").upper()
    if len(cleaned) == 6:
        cleaned += "FF"
    if len(cleaned) != 8 or any(ch not in "0123456789ABCDEF" for ch in cleaned):
        raise HTTPException(status_code=422, detail="Couleur invalide : format hexadecimal attendu.")
    return cleaned


def _spool_id(payload: Any) -> int:
    if not isinstance(payload, dict):
        return 0
    for key in ("id", "spool_id"):
        try:
            value = int(payload.get(key) or 0)
        except (TypeError, ValueError):
            value = 0
        if value > 0:
            return value
    for key in ("spool", "data", "item"):
        value = payload.get(key)
        if isinstance(value, dict):
            nested = _spool_id(value)
            if nested > 0:
                return nested
    return 0


@router.get("/info")
async def real_nfc_demo_info() -> dict[str, Any]:
    return {
        "ok": True,
        "mode": "physical-dual-ntag215",
        "simulation": False,
        "printer_commands": False,
        "writer": "existing-c6-dual-nfc",
        "device_id": DEFAULT_DEVICE_ID,
        "safety": [
            "protected_uid_refused",
            "unknown_occupied_tag_refused",
            "byte_for_byte_readback_required",
            "two_physical_tags_required",
        ],
    }


@session_router.post("/start")
@router.post("/start")
async def real_nfc_demo_start(payload: RealNfcDemoStart, incoming_request: Request) -> dict[str, Any]:
    if not payload.confirmed:
        raise HTTPException(status_code=409, detail="Confirmation utilisateur requise.")
    if payload.gross_weight_g <= payload.core_weight_g:
        raise HTTPException(
            status_code=422,
            detail="Le poids brut doit etre superieur au poids de la bobine vide.",
        )

    dual_code, dual = await _dual_status_authenticated(incoming_request)
    if dual_code != 200:
        raise HTTPException(status_code=503, detail="Etat du graveur NFC indisponible.")
    if isinstance(dual, dict) and bool(dual.get("pending")):
        raise HTTPException(
            status_code=409,
            detail="Une session NFC est deja en cours. Termine-la avant de creer une autre bobine.",
        )

    config = _load_config()
    remaining_g = max(0, payload.gross_weight_g - payload.core_weight_g)
    nominal_g = max(payload.nominal_weight_g, remaining_g)
    weight_used_g = max(0.0, float(nominal_g - remaining_g))

    spool_payload = {
        "brand": payload.brand.strip(),
        "material": payload.material.strip(),
        "subtype": _clean_text(payload.subtype) or None,
        "color_name": payload.color_name.strip(),
        "rgba": _normalize_rgba(payload.color_hex),
        "label_weight": int(nominal_g),
        "core_weight": int(payload.core_weight_g),
        "core_weight_catalog_id": int(payload.core_catalog_id),
        "weight_used": weight_used_g,
        "weight_used_baseline": weight_used_g,
        "data_origin": "wylyn3d-station",
        "note": (
            "Creee depuis la Wylyn3D Station : "
            f"poids brut {payload.gross_weight_g} g, "
            f"bobine vide {payload.core_weight_g} g ({payload.core_name.strip()})."
        ),
    }

    # P36-R3: do not touch Bambuddy if persistent state cannot be saved.
    _preflight_state_storage()

    create_url = config["base_url"] + "/api/v1/inventory/spools"
    create_code, created = await _async_request_json(
        "POST",
        create_url,
        payload=spool_payload,
        api_key=config["api_key"],
    )
    if create_code < 200 or create_code >= 300:
        raise HTTPException(
            status_code=502,
            detail=_detail(created, "Bambuddy a refuse la creation de la bobine."),
        )

    spool_id = _spool_id(created)
    if spool_id <= 0:
        raise HTTPException(
            status_code=502,
            detail="Bobine creee mais identifiant Bambuddy introuvable.",
        )

    # P36-R3: persist the created spool ID BEFORE requesting the remote write.
    # On a crash the operator can reconcile without issuing another CREATE.
    state = {
        **_state_default(),
        "spool_id": spool_id,
        "phase": "spool_created",
        "created_at": time.time(),
        "product": {
            "brand": payload.brand.strip(),
            "material": payload.material.strip(),
            "subtype": _clean_text(payload.subtype),
            "color_name": payload.color_name.strip(),
            "gross_weight_g": payload.gross_weight_g,
            "core_weight_g": payload.core_weight_g,
            "remaining_g": remaining_g,
        },
    }
    _save_state(state)

    write_url = config["base_url"] + "/api/v1/spoolbuddy/nfc/write-tag"
    write_code, queued = await _async_request_json(
        "POST",
        write_url,
        payload={"device_id": DEFAULT_DEVICE_ID, "spool_id": spool_id},
        api_key=config["api_key"],
    )
    if write_code < 200 or write_code >= 300:
        _save_state({
            **_state_default(),
            "spool_id": spool_id,
            "phase": "spool_created_write_failed",
            "error": _detail(queued, "Bambuddy a refuse la session d'ecriture NFC."),
            "created_at": time.time(),
        })
        raise HTTPException(
            status_code=502,
            detail=(
                f"Bobine #{spool_id} creee, mais la session NFC n'a pas demarre : "
                + _detail(queued, "refus Bambuddy")
            ),
        )

    state["phase"] = "queued"
    _save_state(state)

    return {
        "ok": True,
        "simulation": False,
        "spool_id": spool_id,
        "phase": "queued",
        "remaining_g": remaining_g,
        "message": "Bobine creee. Presenter le tag GAUCHE, puis le tag DROIT.",
    }


@router.get("/status")
async def real_nfc_demo_status(
    incoming_request: Request,
    spool_id: int = Query(gt=0),
) -> dict[str, Any]:
    state = _load_state()
    if int(state.get("spool_id") or 0) != spool_id:
        raise HTTPException(status_code=404, detail="Session NFC Wylyn3D inconnue.")

    dual_code, dual = await _dual_status_authenticated(incoming_request)
    if dual_code != 200 or not isinstance(dual, dict):
        return {
            "ok": False,
            "spool_id": spool_id,
            "phase": state.get("phase", "unknown"),
            "pending": bool(state.get("pending_seen")),
            "left_verified": bool(state.get("left_verified")),
            "right_verified": bool(state.get("right_verified")),
            "completed": bool(state.get("completed")),
            "error": "Etat du graveur NFC momentanement indisponible.",
        }

    dual_pending = bool(dual.get("pending"))
    dual_session = dual.get("session")
    if not isinstance(dual_session, dict):
        dual_session = dual
    try:
        dual_spool_id = int(dual_session.get("spool_id") or dual.get("spool_id") or 0)
    except (TypeError, ValueError):
        dual_spool_id = 0

    if dual_pending and dual_spool_id not in (0, spool_id):
        return {
            "ok": False,
            "spool_id": spool_id,
            "phase": "different_session",
            "pending": False,
            "left_verified": bool(state.get("left_verified")),
            "right_verified": bool(state.get("right_verified")),
            "completed": bool(state.get("completed")),
            "error": f"Le graveur traite une autre bobine (#{dual_spool_id}).",
        }

    left = bool(state.get("left_verified"))
    right = bool(state.get("right_verified"))
    pending_seen = bool(state.get("pending_seen"))

    if dual_pending:
        pending_seen = True
        left = left or bool(dual_session.get("left_verified"))
        right = right or bool(dual_session.get("right_verified"))

    # The native bridge makes a completed dual session disappear from the
    # active-status route.  Its two durable aliases are stronger evidence:
    # they are committed only after both physical tags have been reread.
    alias_sides = await asyncio.to_thread(_verified_alias_sides, spool_id)
    left = left or "left" in alias_sides
    right = right or "right" in alias_sides
    if alias_sides:
        pending_seen = True

    completed = bool(state.get("completed")) or (left and right)
    if completed:
        phase = "complete"
    elif dual_pending and left:
        phase = "waiting_right"
    elif dual_pending:
        phase = "waiting_left"
    elif pending_seen:
        phase = "finalizing"
    else:
        phase = "queued"

    next_state = {
        **state,
        "phase": phase,
        "pending_seen": pending_seen,
        "left_verified": left,
        "right_verified": right,
        "completed": completed,
    }
    _save_state(next_state)

    return {
        "ok": True,
        "simulation": False,
        "spool_id": spool_id,
        "phase": phase,
        "pending": dual_pending,
        "left_verified": left,
        "right_verified": right,
        "completed": completed,
        "message": (
            "Ecriture terminee et relue."
            if completed
            else "Presenter le tag DROIT."
            if left
            else "Presenter le tag GAUCHE."
            if dual_pending
            else "Preparation de la session NFC..."
        ),
    }
