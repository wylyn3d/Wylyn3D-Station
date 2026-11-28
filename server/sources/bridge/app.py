from __future__ import annotations

import asyncio
import contextlib
import hashlib
import hmac
import json
import os
import re
import sqlite3
import struct
import time
from datetime import datetime, timedelta, timezone
from pathlib import Path
from urllib.parse import urlsplit
from typing import Any

import httpx
from fastapi import (
    FastAPI,
    HTTPException,
    Response,
    WebSocket,
    WebSocketDisconnect,
)
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel, Field
import w3_uid_release_guard as _w3_uid_guard
from fastapi import Request as _R15Request
from w3_create_intent_guard import IntentLedger as _R15Ledger
from w3_r15_quick_create import (
    LAB_FLAG as _R15_LAB_FLAG,
    verify_lab_gate as _r15_verify_lab_gate,
    validate_create_request as _r15_validate_create_request,
    execute_guarded_create as _r15_execute_guarded_create,
)
from mobile_makerworld_import import (
    build_mobile_makerworld_import_router,
)
from mobile_pipeline_eligibility import (
    build_mobile_pipeline_eligibility_router,
)

CONFIG_PATH = Path(
    os.getenv("WYLYN_CONFIG", "/config/config.json")
)
DB_PATH = Path(
    os.getenv(
        "WYLYN_DB",
        "/data/wylyn3d_bridge.sqlite3",
    )
)


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat()


def load_config() -> dict[str, Any]:
    if not CONFIG_PATH.exists():
        raise RuntimeError(
            f"Configuration introuvable : {CONFIG_PATH}"
        )

    config = json.loads(
        CONFIG_PATH.read_text(encoding="utf-8")
    )

    for field in (
        "bambuddy_url",
        "api_key",
        "printer_id",
    ):
        if not config.get(field):
            raise RuntimeError(
                f"Champ absent du config.json : {field}"
            )

    return config


CONFIG = load_config()

BAMBUDDY_URL = str(
    CONFIG["bambuddy_url"]
).rstrip("/")

BAMBUDDY_KEY = str(CONFIG["api_key"])
PRINTER_ID = int(CONFIG["printer_id"])

# R15: laboratory candidate disabled by default. Never activate by config drift.
_R15_FLAG = os.getenv("WYLYN_R15_CREATE_GUARD", "").strip()
if _R15_FLAG not in ("", _R15_LAB_FLAG):
    raise RuntimeError("Unexpected R15 feature flag")
_R15_ACTIVE = _R15_FLAG == _R15_LAB_FLAG
if _R15_ACTIVE:
    _r15_verify_lab_gate(CONFIG, BAMBUDDY_URL, PRINTER_ID)
_R15_LEDGER = _R15Ledger(DB_PATH)

# WYLYN3D_PORTABLE_NETWORK_PHASE2
# Les parametres locaux sont fournis par l'environnement ou /config/config.json.
# Le repli vers l'adresse historique protege les stations deja installees ;
# il devra etre retire du modele distribue lors de l'assistant d'installation.
def _w3_config_string(env_name: str, config_name: str, fallback: str) -> str:
    value = os.getenv(env_name, "").strip()
    if not value:
        value = str(CONFIG.get(config_name) or "").strip()
    return value or fallback


def _w3_public_url(env_name: str, config_name: str, fallback: str) -> str:
    value = _w3_config_string(env_name, config_name, fallback).rstrip("/")
    parsed = urlsplit(value)
    if parsed.scheme not in {"http", "https"} or not parsed.hostname or parsed.username or parsed.password or parsed.query or parsed.fragment or parsed.path not in {"", "/"}:
        raise RuntimeError(f"URL externe invalide : {env_name}/{config_name}")
    return value


W3_STATION_HOST = _w3_config_string(
    "WYLYN_STATION_HOST", "station_host", "station-host.invalid"
)
if not re.fullmatch(r"[A-Za-z0-9._-]+", W3_STATION_HOST):
    raise RuntimeError("Nom/IP station invalide : WYLYN_STATION_HOST/station_host")
W3_BRIDGE_BACKEND_URL = _w3_public_url(
    "WYLYN_BRIDGE_PUBLIC_URL", "bridge_public_url",
    f"http://{W3_STATION_HOST}:18110",
)
W3_WEB_PUBLIC_URL = _w3_public_url(
    "WYLYN_W3_WEB_BASE", "web_public_url",
    f"http://{W3_STATION_HOST}:18111",
)

SPOOLBUDDY_DEVICE_ID = os.getenv(
    "WYLYN_SPOOLBUDDY_DEVICE_ID",
    "wylyn3d-station-poc",
)

SPOOLBUDDY_HEARTBEAT_SECONDS = int(
    os.getenv(
        "WYLYN_SPOOLBUDDY_HEARTBEAT_SECONDS",
        "5",
    )
)

SERVICE_STARTED_MONOTONIC = time.monotonic()

native_sync_task: asyncio.Task[Any] | None = None
w3_recovery_task: asyncio.Task[Any] | None = None
native_registered = False
native_last_uid: str | None = None

native_status: dict[str, Any] = {
    "device_id": SPOOLBUDDY_DEVICE_ID,
    "registered": False,
    "last_heartbeat": None,
    "last_error": None,
}


def connect_db() -> sqlite3.Connection:
    connection = sqlite3.connect(DB_PATH)
    connection.row_factory = sqlite3.Row
    return connection


def initialise_database() -> None:
    DB_PATH.parent.mkdir(
        parents=True,
        exist_ok=True,
    )

    with connect_db() as connection:
        connection.executescript(
            """
            CREATE TABLE IF NOT EXISTS station_state (
                id INTEGER PRIMARY KEY CHECK (id = 1),
                weight_g REAL,
                stable INTEGER NOT NULL DEFAULT 0,
                left_uid TEXT,
                right_uid TEXT,
                updated_at TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS tag_aliases (
                uid TEXT PRIMARY KEY,
                spool_id INTEGER NOT NULL,
                side TEXT NOT NULL
                    CHECK (
                        side IN (
                            'left',
                            'right',
                            'single'
                        )
                    ),
                created_at TEXT NOT NULL
            );

            CREATE UNIQUE INDEX IF NOT EXISTS
                idx_tag_aliases_spool_side
            ON tag_aliases (spool_id, side);

            CREATE TABLE IF NOT EXISTS w3_external_tag_aliases (
                uid TEXT PRIMARY KEY,
                spool_id INTEGER NOT NULL,
                protocol TEXT NOT NULL,
                read_only INTEGER NOT NULL DEFAULT 1,
                source_side TEXT,
                metadata_json TEXT,
                created_at TEXT NOT NULL,
                updated_at TEXT NOT NULL
            );

            CREATE INDEX IF NOT EXISTS idx_w3_external_tag_aliases_spool
            ON w3_external_tag_aliases (spool_id);

            CREATE TABLE IF NOT EXISTS w3_product_favorites (
                favorite_key TEXT PRIMARY KEY,
                brand TEXT NOT NULL,
                material TEXT NOT NULL,
                subtype TEXT NOT NULL DEFAULT '',
                color_name TEXT NOT NULL,
                color_hex TEXT NOT NULL DEFAULT '',
                created_at TEXT NOT NULL
            );

            CREATE INDEX IF NOT EXISTS idx_w3_product_favorites_lookup
            ON w3_product_favorites (brand, material, subtype, color_name);

            CREATE TABLE IF NOT EXISTS w3_product_facet_favorites (
                facet TEXT NOT NULL
                    CHECK (facet IN ('brand', 'material', 'subtype', 'color')),
                value_key TEXT NOT NULL,
                value TEXT NOT NULL,
                color_hex TEXT NOT NULL DEFAULT '',
                created_at TEXT NOT NULL,
                PRIMARY KEY (facet, value_key)
            );

            CREATE INDEX IF NOT EXISTS idx_w3_product_facet_favorites_lookup
            ON w3_product_facet_favorites (facet, value);
            """
        )

        connection.execute(
            """
            INSERT OR IGNORE INTO station_state (
                id,
                stable,
                updated_at
            )
            VALUES (1, 0, ?)
            """,
            (utc_now(),),
        )

        connection.commit()

    # R2: Durable release fences and NFC leases for all Bridge processes.
    with connect_db() as connection:
        _w3_uid_guard.ensure_tables(connection)


def normalize_uid(value: str) -> str:
    normalized = re.sub(
        r"[^0-9A-Za-z]",
        "",
        value,
    ).upper()

    if len(normalized) < 4:
        raise ValueError(
            "UID vide ou trop court."
        )

    return normalized


def resolve_uid(uid: str | None) -> dict[str, Any] | None:
    if not uid:
        return None

    with connect_db() as connection:
        row = connection.execute(
            """
            SELECT uid, spool_id, side, created_at
            FROM tag_aliases
            WHERE uid = ?
            """,
            (uid,),
        ).fetchone()

    return dict(row) if row else None


def resolve_external_uid(uid: str | None) -> dict[str, Any] | None:
    if not uid:
        return None

    with connect_db() as connection:
        row = connection.execute(
            """
            SELECT uid, spool_id, protocol, read_only, source_side,
                   metadata_json, created_at, updated_at
            FROM w3_external_tag_aliases
            WHERE uid = ?
            """,
            (uid,),
        ).fetchone()

    if not row:
        return None

    result = dict(row)
    result["read_only"] = bool(result.get("read_only"))
    return result


def _w3_release_orphan_aliases(spool_id: int) -> dict[str, int]:
    with connect_db() as connection:
        regular = connection.execute(
            "DELETE FROM tag_aliases WHERE spool_id = ?",
            (int(spool_id),),
        ).rowcount
        external = connection.execute(
            "DELETE FROM w3_external_tag_aliases WHERE spool_id = ?",
            (int(spool_id),),
        ).rowcount
        connection.commit()
    return {
        "regular_aliases_released": int(regular or 0),
        "external_aliases_released": int(external or 0),
    }


def get_station_state() -> dict[str, Any]:
    with connect_db() as connection:
        row = connection.execute(
            """
            SELECT
                weight_g,
                stable,
                left_uid,
                right_uid,
                updated_at
            FROM station_state
            WHERE id = 1
            """
        ).fetchone()

    state = dict(row)
    state["stable"] = bool(state["stable"])

    state["left_alias"] = resolve_uid(
        state["left_uid"]
    )
    state["right_alias"] = resolve_uid(
        state["right_uid"]
    )

    return state


def update_station_state(
    **changes: Any,
) -> dict[str, Any]:
    allowed = {
        "weight_g",
        "stable",
        "left_uid",
        "right_uid",
    }

    invalid = set(changes) - allowed

    if invalid:
        raise ValueError(
            f"Champs invalides : {invalid}"
        )

    changes["updated_at"] = utc_now()

    columns = ", ".join(
        f"{field} = ?"
        for field in changes
    )

    values = list(changes.values())
    values.append(1)

    with connect_db() as connection:
        connection.execute(
            f"""
            UPDATE station_state
            SET {columns}
            WHERE id = ?
            """,
            values,
        )
        connection.commit()

    return get_station_state()


async def bambuddy_get(
    possible_paths: list[str],
) -> Any:
    headers = {
        "X-API-Key": BAMBUDDY_KEY,
        "Accept": "application/json",
    }

    last_status: int | None = None

    async with httpx.AsyncClient(
        timeout=8
    ) as client:
        for path in possible_paths:
            response = await client.get(
                f"{BAMBUDDY_URL}{path}",
                headers=headers,
            )

            last_status = response.status_code

            if response.status_code == 404:
                continue

            response.raise_for_status()

            if not response.content:
                return None

            return response.json()

    raise RuntimeError(
        "Route Bambuddy introuvable "
        f"(dernier statut : {last_status})."
    )



async def bambuddy_request(
    method: str,
    path: str,
    payload: dict[str, Any] | None = None,
) -> Any:
    headers = {
        "X-API-Key": BAMBUDDY_KEY,
        "Accept": "application/json",
    }

    if payload is not None:
        headers["Content-Type"] = "application/json"

    async with httpx.AsyncClient(
        timeout=8
    ) as client:
        response = await client.request(
            method,
            f"{BAMBUDDY_URL}{path}",
            headers=headers,
            json=payload,
        )

    if response.status_code >= 400:
        raise RuntimeError(
            f"{method} {path} → "
            f"HTTP {response.status_code}: "
            f"{response.text[:500]}"
        )

    if not response.content:
        return None

    return response.json()


def normalize_device_list(data: Any) -> list[dict[str, Any]]:
    if isinstance(data, list):
        return data

    if isinstance(data, dict):
        for key in (
            "items",
            "devices",
            "results",
        ):
            value = data.get(key)

            if isinstance(value, list):
                return value

    return []


async def ensure_native_spoolbuddy() -> None:
    global native_registered

    if native_registered:
        return

    devices = await bambuddy_request(
        "GET",
        "/api/v1/spoolbuddy/devices",
    )

    device_list = normalize_device_list(devices)

    existing = next(
        (
            device
            for device in device_list
            if device.get("device_id")
            == SPOOLBUDDY_DEVICE_ID
        ),
        None,
    )

    if existing is None:
        await bambuddy_request(
            "POST",
            "/api/v1/spoolbuddy/devices/register",
            {
                "device_id": SPOOLBUDDY_DEVICE_ID,
                "hostname": "Wylyn3D-Station-POC",
                "ip_address": W3_STATION_HOST,
                "firmware_version": "0.2.0-bridge",
                "has_nfc": True,
                "has_scale": True,
                "tare_offset": 0,
                "calibration_factor": 1.0,
                "nfc_reader_type": "dual-nfc",
                "nfc_connection": "wylyn3d-bridge",
                "backend_url":
                    W3_BRIDGE_BACKEND_URL,
                "has_backlight": True,
            },
        )

        print(
            "[SpoolBuddy native] "
            "Périphérique enregistré.",
            flush=True,
        )

    native_registered = True
    native_status["registered"] = True


async def send_native_tag_removed(
    uid: str,
) -> None:
    route = "/api/v1/spoolbuddy/nfc/tag-removed"

    errors: list[str] = []

    payloads = [
        {
            "device_id": SPOOLBUDDY_DEVICE_ID,
            "tag_uid": uid,
        },
        {
            "device_id": SPOOLBUDDY_DEVICE_ID,
        },
    ]

    for payload in payloads:
        try:
            await bambuddy_request(
                "POST",
                route,
                payload,
            )
            return
        except Exception as exc:
            errors.append(str(exc))

    raise RuntimeError(
        "Impossible de signaler le retrait NFC : "
        + " | ".join(errors)
    )


async def native_spoolbuddy_iteration() -> None:
    global native_last_uid

    await ensure_native_spoolbuddy()

    state = get_station_state()

    # WYLYN3D_SPOOLBUDDY_COMMAND_CAPTURE_V1
    heartbeat_response = await bambuddy_request(
        "POST",
        (
            "/api/v1/spoolbuddy/devices/"
            f"{SPOOLBUDDY_DEVICE_ID}/heartbeat"
        ),
        {
            "nfc_ok": True,
            "scale_ok": True,
            "uptime_s": int(
                time.monotonic()
                - SERVICE_STARTED_MONOTONIC
            ),
            "firmware_version": "0.2.0-bridge",
            "ip_address": W3_STATION_HOST,
            "nfc_reader_type": "dual-nfc",
            "nfc_connection": "wylyn3d-bridge",
            "backend_url":
                W3_BRIDGE_BACKEND_URL,
            "system_stats": {
                "platform": "wylyn3d-bridge",
                "mode": "simulation",
                "nfc_readers": 2,
            },
        },
    )

    native_status["last_heartbeat"] = utc_now()
    native_status["last_error"] = None

    if isinstance(heartbeat_response, dict):
        native_status["pending_command"] = (
            heartbeat_response.get("pending_command")
        )
        native_status["pending_write_payload"] = (
            heartbeat_response.get("pending_write_payload")
        )
        native_status["pending_system_payload"] = (
            heartbeat_response.get("pending_system_payload")
        )
        native_status["tare_offset"] = (
            heartbeat_response.get("tare_offset")
        )
        native_status["calibration_factor"] = (
            heartbeat_response.get("calibration_factor")
        )

        if native_status["pending_command"]:
            print(
                "[SpoolBuddy native] Commande en attente :",
                native_status["pending_command"],
                native_status["pending_write_payload"],
                flush=True,
            )

    if state["weight_g"] is not None:
        await bambuddy_request(
            "POST",
            "/api/v1/spoolbuddy/scale/reading",
            {
                "device_id": SPOOLBUDDY_DEVICE_ID,
                "weight_grams": state["weight_g"],
                "stable": state["stable"],
                "raw_adc": None,
            },
        )

    # Bambuddy natif gère un seul tag visible.
    # Le lecteur gauche est donc prioritaire.
    # Le lecteur droit reste un alias Wylyn3D.
    current_uid = (
        state["left_uid"]
        or state["right_uid"]
    )

    if current_uid == native_last_uid:
        return

    if current_uid:
        await bambuddy_request(
            "POST",
            "/api/v1/spoolbuddy/nfc/tag-scanned",
            {
                "device_id": SPOOLBUDDY_DEVICE_ID,
                "tag_uid": current_uid,
                "tag_type": "NTAG215",
                "sak": 0,
                "raw_blocks": {
                    "reader_side": (
                        "left"
                        if state["left_uid"]
                        else "right"
                    ),
                    "source": "wylyn3d-bridge",
                    "simulated": True,
                },
            },
        )

        native_last_uid = current_uid
        return

    if native_last_uid:
        await send_native_tag_removed(
            native_last_uid
        )

    native_last_uid = None


async def native_spoolbuddy_loop() -> None:
    while True:
        try:
            await native_spoolbuddy_iteration()

        except asyncio.CancelledError:
            raise

        except Exception as exc:
            native_status["last_error"] = str(exc)

            print(
                "[SpoolBuddy native] Erreur :",
                exc,
                flush=True,
            )

        await asyncio.sleep(
            SPOOLBUDDY_HEARTBEAT_SECONDS
        )



class ProductFavoriteInput(BaseModel):
    brand: str
    material: str
    subtype: str | None = None
    color_name: str
    color_hex: str | None = None


class ProductFacetFavoriteInput(BaseModel):
    facet: str
    value: str
    color_hex: str | None = None


class QuickSpoolCreateInput(BaseModel):
    material: str | None = None
    subtype: str | None = None
    color_name: str | None = None
    rgba: str | None = None
    brand: str | None = None

    label_weight: int = Field(
        default=1000,
        gt=0,
        le=10000,
    )

    core_weight: int = Field(
        default=250,
        ge=0,
        le=5000,
    )

    # Creation sans ancienne balance simulee sauf demande explicite.
    use_station_weight: bool = False

    gross_weight_g: float | None = Field(
        default=None,
        ge=0,
        le=100000,
    )

    slicer_filament_name: str | None = None
    storage_location: str | None = None
    note: str | None = None

    tag_type: str = "NTAG215"

    # WYLYN3D_QUICK_CREATE_V3_SAFE_HMI_NFC
    # False pour le workflow réel HMI :
    # les anciens UID de station_state ne doivent surtout
    # pas être attribués à la nouvelle bobine.
    associate_detected_tags: bool = False

    # Si True, la création est suivie immédiatement par
    # l'armement du write_tag Bambuddy pour la station.
    queue_nfc_write: bool = False


class WeightInput(BaseModel):
    grams: float = Field(
        ge=0,
        le=100000,
    )
    stable: bool = True


class TagInput(BaseModel):
    uid: str


class LinkTagsInput(BaseModel):
    spool_id: int = Field(gt=0)
    left_uid: str | None = None
    right_uid: str | None = None


app = FastAPI(
    title="Wylyn3D Bridge",
    version="0.1.0",
)

# WYLYN3D_SECURITY_PHASE1: le Web utilise deja le proxy /api/ de nginx.
# Des origines directes vers le Bridge doivent etre autorisees explicitement.
WYLYN_CORS_ORIGINS = [
    origin.strip()
    for origin in os.getenv("WYLYN_CORS_ORIGINS", "").split(",")
    if origin.strip()
]
if "*" in WYLYN_CORS_ORIGINS:
    raise RuntimeError("WYLYN_CORS_ORIGINS doit contenir des origines explicites, pas '*'.")

# Routes de simulation conservees pour developpement uniquement.
WYLYN_ENABLE_SIMULATION = os.getenv(
    "WYLYN_ENABLE_SIMULATION", "false"
).strip().lower() in {"1", "true", "yes", "on"}


def _w3_require_simulation_enabled() -> None:
    if not WYLYN_ENABLE_SIMULATION:
        raise HTTPException(
            status_code=403,
            detail="Simulation desactivee sur ce Bridge.",
        )


app.add_middleware(
    CORSMiddleware,
    allow_origins=WYLYN_CORS_ORIGINS,
    allow_credentials=False,
    allow_methods=["GET", "POST", "PUT", "PATCH", "DELETE", "OPTIONS"],
    allow_headers=["Content-Type", "Authorization", "X-API-Key"],
)

# WYLYN3D AUTH TRANSITION PHASE3: OBSERVATION SANS BLOCAGE.
# Le navigateur n'est pas encore authentifié. NE PAS exposer ce service
# sur Internet : l'authentification globale viendra après validation ESP.
from fastapi import Request as _W3AuthRequest

_W3_STATION_TOKEN_DIGEST = str(
    os.environ.get("WYLYN_STATION_TOKEN_SHA256")
    or CONFIG.get("station_token_sha256")
    or ""
).strip().lower()
if _W3_STATION_TOKEN_DIGEST and not re.fullmatch(r"[a-f0-9]{64}", _W3_STATION_TOKEN_DIGEST):
    raise RuntimeError("station_token_sha256 doit contenir un SHA256 hexadécimal de 64 caracteres")

_w3_auth_seen_valid = 0
_w3_auth_seen_invalid = 0
_w3_auth_seen_untokened = 0

# Phase 4 : rapport anonyme par methode et modele de route.
# Jamais d'UID NFC, de token, d'adresse IP ou de corps HTTP dans les statistiques.
_W3_AUTH_ROUTE_LIMIT = 160
_w3_auth_route_counts: dict[tuple[str, str], dict[str, int]] = {}
_w3_auth_route_overflow = 0


def _w3_auth_route_template(request: _W3AuthRequest) -> str:
    # Le routeur FastAPI renseigne scope["route"] pendant call_next().
    # Sur une route non reconnue, ne JAMAIS utiliser le chemin brut : il
    # pourrait contenir des UIDs NFC ou des identifiants utilisateurs.
    route = request.scope.get("route")
    template = getattr(route, "path", None)
    if isinstance(template, str) and template.startswith("/api/"):
        return template
    return "/api/<unmatched>"


# 5D-C: lecture dynamique ; la modification de config.json est visible sans
# redémarrage, et une lecture transitoire ratée garde le dernier état connu.
_w3_last_legacy_allowed = True

def _w3_legacy_token_allowed() -> bool:
    global _w3_last_legacy_allowed
    try:
        import json as _json
        setting = _json.loads(CONFIG_PATH.read_text(encoding='utf-8'))
        if isinstance(setting, dict):
            _w3_last_legacy_allowed = setting.get('legacy_station_token_enabled') is not False
    except (OSError, ValueError):
        pass
    return _w3_last_legacy_allowed


def _w3_station_authenticated(value: str) -> bool:
    if not value.startswith("Bearer "):
        return False
    presented = value[7:]
    if len(presented) != 64 or not re.fullmatch(r"[0-9a-fA-F]{64}", presented):
        return False
    digest = hashlib.sha256(presented.encode("ascii")).hexdigest()
    # 5D-C: un jeton historique n'est accepté que si le réglage dynamique
    # est explicitement activé. La valeur absente conserve la compatibilité.
    if _W3_STATION_TOKEN_DIGEST and hmac.compare_digest(digest, _W3_STATION_TOKEN_DIGEST):
        return _w3_legacy_token_allowed()
    # Une station appairée possède une empreinte indépendante et révocable.
    from w3_station_pairing import accepted_station_digest, record_station_activity
    if not accepted_station_digest(DB_PATH, digest):
        return False
    # Ne jamais faire dépendre l'authentification des métriques d'activité.
    record_station_activity(DB_PATH, digest)
    return True


@app.middleware("http")
async def _w3_station_auth_observe(request: _W3AuthRequest, call_next):
    # OBSERVATION UNIQUEMENT : ne refuse aucune API metier.
    # Identifier le type d'appel, jamais l'identite du client.
    global _w3_auth_seen_valid, _w3_auth_seen_invalid, _w3_auth_seen_untokened
    global _w3_auth_route_overflow
    monitored = (
        request.url.path.startswith("/api/")
        and request.url.path not in {
            "/api/auth/station/check", "/api/auth/station/metrics",
            "/api/auth/station/scope-report"
        }
    )
    kind = None
    if monitored:
        header = request.headers.get("authorization", "")
        if _w3_station_authenticated(header):
            _w3_auth_seen_valid += 1
            kind = "station"
        elif header.startswith("Bearer "):
            _w3_auth_seen_invalid += 1
            kind = "invalid"
        else:
            _w3_auth_seen_untokened += 1
            kind = "other"
    response = await call_next(request)
    if monitored:
        key = (request.method, _w3_auth_route_template(request))
        if key not in _w3_auth_route_counts and len(_w3_auth_route_counts) >= _W3_AUTH_ROUTE_LIMIT:
            _w3_auth_route_overflow += 1
        else:
            row = _w3_auth_route_counts.setdefault(
                key,
                {"station": 0, "other": 0, "invalid": 0, "2xx": 0, "4xx": 0, "5xx": 0},
            )
            row[kind] += 1
            if 200 <= response.status_code < 300:
                row["2xx"] += 1
            elif 400 <= response.status_code < 500:
                row["4xx"] += 1
            elif response.status_code >= 500:
                row["5xx"] += 1
    return response


@app.get("/api/auth/station/check", include_in_schema=False)
async def _w3_auth_station_check(request: _W3AuthRequest):
    if not _W3_STATION_TOKEN_DIGEST:
        raise HTTPException(status_code=503, detail="Jeton station non configure sur le Bridge")
    if not _w3_station_authenticated(request.headers.get("authorization", "")):
        raise HTTPException(status_code=401, detail="Jeton station refuse")
    return {"authorized": True, "mode": "observation"}


@app.get("/api/auth/station/metrics", include_in_schema=False)
async def _w3_auth_station_metrics(request: _W3AuthRequest):
    if not _w3_station_authenticated(request.headers.get("authorization", "")):
        raise HTTPException(status_code=401, detail="Jeton station refuse")
    routes = [
        {
            "method": method,
            "route": path,
            "with_station_token": row["station"],
            "without_token": row["other"],
            "invalid_token": row["invalid"],
            "success_2xx": row["2xx"],
            "client_errors_4xx": row["4xx"],
            "server_errors_5xx": row["5xx"],
        }
        for (method, path), row in _w3_auth_route_counts.items()
    ]
    routes.sort(key=lambda x: (-(x["with_station_token"] + x["without_token"] + x["invalid_token"]), x["route"], x["method"]))
    return {
        "mode": "observation",
        "station_authenticated_requests": _w3_auth_seen_valid,
        "invalid_bearer_requests": _w3_auth_seen_invalid,
        "other_requests": _w3_auth_seen_untokened,
        "routes": routes,
        "routes_ignored_over_limit": _w3_auth_route_overflow,
        "notes": "Compteurs depuis le dernier redemarrage Bridge; aucun payload, UID ou token conserve.",
    }


websocket_clients: set[WebSocket] = set()


async def broadcast(
    event: str,
    data: Any,
) -> None:
    disconnected: list[WebSocket] = []

    message = {
        "event": event,
        "data": data,
    }

    for websocket in list(
        websocket_clients
    ):
        try:
            await websocket.send_json(message)
        except Exception:
            disconnected.append(websocket)

    for websocket in disconnected:
        websocket_clients.discard(websocket)


# W3 1.8.79 - Telemetrie U177 isolee de station_state et Bambuddy.
from w3_live_scale import install as install_w3_live_scale
install_w3_live_scale(app, broadcast)


async def _w3_recovery_audit_loop() -> None:
    # Laisser le heartbeat SpoolBuddy/Bambuddy se rétablir avant la reprise.
    await asyncio.sleep(2)

    while True:
        try:
            async with w3_nfc_authoritative.lock:
                result = await w3_nfc_authoritative.recovery_audit()

            changes = (
                len(result.get('prepared_sessions_completed', []))
                + len(result.get('recycled_spools_finalized', []))
                + len(result.get('pending_weight_recovered', []))
            )
            attention = (
                len(result.get('needs_physical_resume', []))
                + len(result.get('needs_finalize_resume', []))
                + len(result.get('pending_weight_conflicts', []))
                + len(result.get('errors', []))
            )
            if changes or attention:
                print(
                    "[W3 RECOVERY] audit : "
                    f"changes={changes} attention={attention} "
                    f"pending_weight={len(result.get('pending_weight_events', []))}"
                )
        except asyncio.CancelledError:
            raise
        except Exception as exc:
            # Un Bambuddy indisponible ne doit jamais empêcher le Bridge de tourner.
            print("[W3 RECOVERY] audit différé/échoué :", exc)

        await asyncio.sleep(60)


@app.on_event("startup")
async def startup_event() -> None:
    global native_sync_task, w3_recovery_task

    initialise_database()
    if _R15_ACTIVE:
        # Durable journal in the SAME Bridge /data SQLite file (backed up by R8).
        _R15_LEDGER.initialize()

    native_sync_task = asyncio.create_task(
        native_spoolbuddy_loop()
    )
    asyncio.create_task(_w3_armed_ams_configs_loop())
    w3_recovery_task = asyncio.create_task(
        _w3_recovery_audit_loop()
    )


@app.on_event("shutdown")
async def shutdown_event() -> None:
    global native_sync_task, w3_recovery_task

    tasks = [
        task
        for task in (native_sync_task, w3_recovery_task)
        if task is not None
    ]

    for task in tasks:
        task.cancel()

    for task in tasks:
        with contextlib.suppress(asyncio.CancelledError):
            await task

    native_sync_task = None
    w3_recovery_task = None


@app.get("/")
async def root() -> dict[str, Any]:
    return {
        "service": "Wylyn3D Bridge",
        "version": "0.1.0",
        "health": "/api/health",
        "state": "/api/state",
        "websocket": "/ws",
    }


@app.get("/api/health")
async def health() -> dict[str, Any]:
    bambuddy_ok = False
    bambuddy_error: str | None = None

    try:
        await bambuddy_get(
            [
                "/api/v1/printers/",
                "/api/v1/printers",
            ]
        )
        bambuddy_ok = True
    except Exception as exc:
        bambuddy_error = str(exc)

    return {
        "bridge": "ok",
        "bambuddy": (
            "ok"
            if bambuddy_ok
            else "error"
        ),
        "bambuddy_error": bambuddy_error,
        "printer_id": PRINTER_ID,
        "database": str(DB_PATH),
        "spoolbuddy_native": native_status,
    }


@app.get("/api/state")
async def state() -> dict[str, Any]:
    return get_station_state()


@app.post("/api/simulate/weight")
async def simulate_weight(
    payload: WeightInput,
) -> dict[str, Any]:
    _w3_require_simulation_enabled()
    state = update_station_state(
        weight_g=payload.grams,
        stable=int(payload.stable),
    )

    await broadcast("state", state)
    return state


@app.post("/api/simulate/nfc/{side}")
async def simulate_nfc(
    side: str,
    payload: TagInput,
) -> dict[str, Any]:
    _w3_require_simulation_enabled()
    if side not in ("left", "right"):
        raise HTTPException(
            status_code=400,
            detail=(
                "Le côté doit être "
                "'left' ou 'right'."
            ),
        )

    try:
        uid = normalize_uid(payload.uid)
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail=str(exc),
        ) from exc

    current = get_station_state()

    opposite_uid = (
        current["right_uid"]
        if side == "left"
        else current["left_uid"]
    )

    if opposite_uid == uid:
        raise HTTPException(
            status_code=409,
            detail=(
                "Même UID détecté des deux côtés. "
                "Présentez un deuxième tag différent."
            ),
        )

    field = (
        "left_uid"
        if side == "left"
        else "right_uid"
    )

    state = update_station_state(
        **{field: uid}
    )

    await broadcast("state", state)
    return state


@app.delete("/api/simulate/nfc/{side}")
async def clear_simulated_nfc(
    side: str,
) -> dict[str, Any]:
    _w3_require_simulation_enabled()
    if side not in ("left", "right"):
        raise HTTPException(
            status_code=400,
            detail=(
                "Le côté doit être "
                "'left' ou 'right'."
            ),
        )

    field = (
        "left_uid"
        if side == "left"
        else "right_uid"
    )

    state = update_station_state(
        **{field: None}
    )

    await broadcast("state", state)
    return state



# W3_P21D_BRIDGE_FLOW_START
# Registries are isolated from Bambuddy consumption and dual NFC jobs.
# They record whether a real first weighing has occurred for a prepared spool.
import math as _w3_p21d_math
from fastapi import Request as _W3P21DRequest
from pydantic import BaseModel as _W3P21DBaseModel, Field as _W3P21DField

_W3_P21D_TABLE = 'w3_p21d_prepared_spools'
_W3_P21D_LOCK = asyncio.Lock()


def _w3_p21d_ensure_registry():
    with connect_db() as db:
        db.execute('''CREATE TABLE IF NOT EXISTS w3_p21d_prepared_spools (
            spool_id INTEGER PRIMARY KEY,
            nominal_g INTEGER NOT NULL,
            core_g INTEGER NOT NULL,
            created_at TEXT NOT NULL,
            gross_g REAL,
            remaining_g REAL,
            weighed_at TEXT,
            encoded_at TEXT
        )''')
        db.commit()


def _w3_p21d_entry(spool_id: int):
    _w3_p21d_ensure_registry()
    with connect_db() as db:
        record = db.execute('''SELECT * FROM w3_p21d_prepared_spools
                               WHERE spool_id=?''', (int(spool_id),)).fetchone()
        return dict(record) if record is not None else None


def _w3_p21d_status(spool_id: int) -> str | None:
    row = _w3_p21d_entry(spool_id)
    if row is None:
        return None
    if row.get('encoded_at'):
        return 'encoded'
    if row.get('weighed_at'):
        return 'weighed'
    return 'prepared'


def _w3_p21d_register_spool(spool_id: int, nominal_g: int, core_g: int):
    _w3_p21d_ensure_registry()
    with connect_db() as db:
        db.execute('''INSERT INTO w3_p21d_prepared_spools
            (spool_id,nominal_g,core_g,created_at)
            VALUES(?,?,?,?)''', (int(spool_id), int(nominal_g), int(core_g), utc_now()))
        db.commit()


def _w3_p21d_mark_encoded(spool_id: int):
    # Called only AFTER verified physical result, Bambuddy acknowledged and
    # authoritative session completed. Never forge a missing first weigh.
    row = _w3_p21d_entry(spool_id)
    if row is None or not row.get('weighed_at'):
        return
    with connect_db() as db:
        db.execute('''UPDATE w3_p21d_prepared_spools
            SET encoded_at=? WHERE spool_id=? AND weighed_at IS NOT NULL''',
            (utc_now(), int(spool_id)))
        db.commit()


class _W3P21DWeighInput(_W3P21DBaseModel):
    spool_id: int = _W3P21DField(gt=0)
    gross_weight_g: float = _W3P21DField(ge=30, le=5000)
    stable: bool


@app.get('/api/station/spools/prepared')
async def _w3_p21d_prepared_list(request: _W3P21DRequest):
    if request.scope.get('w3_p21c_station_authenticated') is not True:
        raise HTTPException(401, 'Jeton Station requis.')
    _w3_p21d_ensure_registry()
    with connect_db() as db:
        rows = db.execute('''SELECT spool_id,nominal_g,core_g,gross_g,
            remaining_g,weighed_at,encoded_at FROM w3_p21d_prepared_spools
            ORDER BY spool_id DESC LIMIT 512''').fetchall()
    return {'items': [dict(row, status=('encoded' if row['encoded_at']
                else 'weighed' if row['weighed_at'] else 'prepared'))
            for row in rows]}


@app.post('/api/station/spools/weigh')
async def _w3_p21d_weigh_spool(payload: _W3P21DWeighInput,
                              request: _W3P21DRequest):
    if request.scope.get('w3_p21c_station_authenticated') is not True:
        raise HTTPException(401, 'Jeton Station requis.')
    if payload.stable is not True or not _w3_p21d_math.isfinite(payload.gross_weight_g):
        raise HTTPException(422, 'Mesure U177 stable et numerique requise.')
    async with _W3_P21D_LOCK:
        record = _w3_p21d_entry(payload.spool_id)
        if record is None:
            raise HTTPException(404, 'Bobine non preparee par la Station.')
        if record['encoded_at']:
            raise HTTPException(409, 'Bobine deja encodee, ne pas repeser ici.')
        if _w3_pending_write_payload_dict() is not None:
            raise HTTPException(409, 'Une autre session NFC est active.')
        gross = round(float(payload.gross_weight_g), 2)
        # A committed first reading is immutable. A retried HTTP request
        # for the SAME mass is safe after network failure.
        if record['weighed_at']:
            if abs(gross-float(record['gross_g'])) > 1.0:
                raise HTTPException(409, 'Premiere pesee deja validee. Reprise NFC uniquement.')
            return {'status':'already_weighed','spool_id':payload.spool_id,
                    'gross_weight_g':record['gross_g'],
                    'remaining_g':record['remaining_g']}
        inventory = _w3_spool_list(await bambuddy_get([
            '/api/v1/inventory/spools?include_archived=true',
            '/api/v1/inventory/spools',
        ]))
        current = next((s for s in inventory if
            int(s.get('id') or 0)==payload.spool_id), None)
        if current is None or current.get('archived_at'):
            raise HTTPException(404, 'Bobine absente/archivée chez Bambuddy.')
        if (int(current.get('label_weight') or 0)!=int(record['nominal_g'])
                or int(current.get('core_weight') or 0)!=int(record['core_g'])):
            raise HTTPException(409, 'Nominal ou mandrin modifie: verification manuelle requise.')
        if current.get('tag_uid'):
            raise HTTPException(409, 'Bobine deja associee a un tag.')
        core=float(record['core_g'])
        nominal=float(record['nominal_g'])
        if gross < core + 5 or gross > core + nominal + max(150., nominal*.1):
            raise HTTPException(422, 'Poids incoherent avec le mandrin et le nominal.')
        remaining=min(nominal, max(0., gross-core))
        weight_used=max(0.,nominal-remaining)
        # Native Bambuddy scale route, already used by validated P20R1.
        # Avoid treating a first weigh as print consumption with PATCH.
        await bambuddy_request('POST',
            '/api/v1/spoolbuddy/scale/update-spool-weight',
            {'spool_id':payload.spool_id, 'weight_grams':gross})
        fresh_list = _w3_spool_list(await bambuddy_get([
            '/api/v1/inventory/spools?include_archived=true',
            '/api/v1/inventory/spools',
        ]))
        fresh = next((s for s in fresh_list if
            int(s.get('id') or 0)==payload.spool_id), None)
        if fresh is None or abs(float(fresh.get('weight_used') or 0)-weight_used)>1.0:
            raise HTTPException(502, 'Relecture Bambuddy ne confirme pas la pesee. NFC interdit.')
        # Only then record the first real measurement in the Bridge.
        with connect_db() as db:
            db.execute('''UPDATE w3_p21d_prepared_spools
                SET gross_g=?, remaining_g=?, weighed_at=?
                WHERE spool_id=? AND weighed_at IS NULL''',
                (gross,round(remaining,2),utc_now(),payload.spool_id))
            db.commit()
        return {'status':'weighed','spool_id':payload.spool_id,
                'gross_weight_g':gross,'remaining_g':round(remaining,2),
                'nominal_g':int(nominal),'core_g':int(core)}
# W3_P21D_BRIDGE_FLOW_END

# W3_P22_WEB_STATES_20261025
# Browser session and CSRF are enforced by the existing w3_web_guard middleware.
# Do NOT reuse the Station-only endpoint: browsers have no Station bearer token.
@app.post('/api/web/spools/prepare')
async def _w3_p22_web_prepare_spool(payload: QuickSpoolCreateInput):
    # Creation sans pesee UNIQUEMENT. Interdit les faux poids et toute NFC.
    if (payload.use_station_weight is not False
            or payload.gross_weight_g is not None
            or payload.associate_detected_tags is not False
            or payload.queue_nfc_write is not False
            or payload.tag_type != 'NTAG215'):
        raise HTTPException(status_code=422,
            detail='P22: preparation Web sans pesee, sans UID et sans NFC uniquement.')
    if (not 1 <= payload.label_weight <= 5000
            or not 0 <= payload.core_weight <= 4995):
        raise HTTPException(status_code=422,
            detail='P22: poids incompatibles avec la premiere pesee U177 (max 5000g).')
    if not str(payload.storage_location or '').strip():
        payload.storage_location = 'Stock'
    # The existing tested quick-create owns ALL Bambuddy create logic.
    result = await quick_create_spool(payload)
    spool_id = int(result.get('spool_id') or 0) if isinstance(result, dict) else 0
    if spool_id <= 0:
        raise HTTPException(502,
            'Creation potentiellement effectuee : identifiant manquant. Verifier Bambuddy AVANT de recommencer.')
    try:
        _w3_p21d_register_spool(spool_id, payload.label_weight, payload.core_weight)
    except Exception as exc:
        raise HTTPException(502,
            f'Bobine #{spool_id} creee chez Bambuddy mais statut P22 non enregistre ; ne pas recreer : {exc}') from exc
    result['workflow_state'] = 'prepared'
    result['first_weigh_required'] = True
    return result


@app.get('/api/web/spools/inventory')
async def _w3_p22_web_spool_inventory():
    # Read-only view for browser: leave original /api/station/spools unchanged.
    payload = await station_existing_spools()
    _w3_p21d_ensure_registry()
    with connect_db() as db:
        records = db.execute("""SELECT spool_id, nominal_g, core_g,
            gross_g, remaining_g, weighed_at, encoded_at
            FROM w3_p21d_prepared_spools""").fetchall()
    by_id = {int(r['spool_id']): dict(r) for r in records}
    for item in payload.get('spools', []):
        sid = int(item.get('spool_id') or 0)
        record = by_id.get(sid)
        if record is None:
            item['workflow_state'] = None  # Legacy: do not invent a status.
            item['nominal_g'] = None
            continue
        tags = item.get('tags') or []
        if record['encoded_at']:
            # If both aliases have been removed, no longer claim NFC present.
            state = 'encoded' if len({t['uid'] for t in tags}) >= 2 else 'nfc_missing'
        elif record['weighed_at']:
            state = 'weighed'
        else:
            state = 'prepared'
        item['workflow_state'] = state
        item['nominal_g'] = int(record['nominal_g'])
        item['core_g'] = int(record['core_g'])
        item['first_weighed_at'] = record['weighed_at']
        if state == 'prepared':
            # Weight_used=0 in Bambuddy is nominal only, NOT a real measure.
            item['remaining_g'] = None
    return payload


# W3_P21C_STATION_PREPARE_ROUTE
# Preparation = creation dans Bambuddy SANS pesee, association UID ou encodage.
# Route volontairement separee de la creation rapide Web.
from fastapi import Request as _W3P21CRequest


@app.post('/api/station/spools/prepare')
async def _w3_p21c_prepare_spool(payload: QuickSpoolCreateInput, request: _W3P21CRequest):
    # Seul le middleware w3_web_guard peut poser ce drapeau apres validation
    # cryptographique du jeton Station. Fail closed si guard inactif.
    if request.scope.get('w3_p21c_station_authenticated') is not True:
        raise HTTPException(status_code=401, detail='Jeton Station requis.')
    # Refus de tout mode pouvant lire une mesure simulee, prendre possession
    # des tags actuellement presents ou programmer des ecritures NFC.
    if (payload.use_station_weight is not False
            or payload.gross_weight_g is not None
            or payload.associate_detected_tags is not False
            or payload.queue_nfc_write is not False
            or payload.tag_type != 'NTAG215'
            or payload.storage_location != 'Stock'
            or not str(payload.brand or '').strip()
            or not str(payload.material or '').strip()
            or not str(payload.color_name or '').strip()
            or not (250 <= payload.label_weight <= 5000)
            or not (0 <= payload.core_weight <= 5000)):
        raise HTTPException(
            status_code=422,
            detail='Preparation Station: poids inconnu et zero operation NFC obligatoires.',
        )
    # La logique Bambuddy de la route Web reste l'unique implementation
    # de la creation. Aucun nouveau chemin de mutation n'est duplique.
    result = await quick_create_spool(payload)
    if not isinstance(result, dict) or int(result.get('spool_id') or 0)<=0:
        raise HTTPException(502, 'Creation reussie mais identification impossible : verifier Bambuddy.')
    try:
        _w3_p21d_register_spool(int(result['spool_id']),payload.label_weight,payload.core_weight)
    except Exception as exc:
        # Never claim failure means the spool doesn't exist: no auto-retry.
        raise HTTPException(502,f'Bobine #{result["spool_id"]} creee; statut prepare non enregistre : {exc}') from exc
    return result


# W3_P21C_STATION_PREPARE_ROUTE_END

# R16 (LAB ONLY): browser discovers whether durable create mode is enabled.
# Existing Web auth middleware protects this API when enforcement is active.
@app.get("/api/w3/r15/create-capabilities", include_in_schema=False)
async def _r16_create_capabilities() -> dict[str, Any]:
    return {
        "version": 1,
        "enabled": _R15_ACTIVE,
        "requires_key": _R15_ACTIVE,
        "untagged_unweighed_only": _R15_ACTIVE,
    }


@app.post("/api/spools/quick-create")
async def _r15_quick_create_public_route(
    payload: QuickSpoolCreateInput,
    request: _R15Request,
) -> dict[str, Any]:
    return await quick_create_spool(payload, _r15_request=request)


async def quick_create_spool(
    payload: QuickSpoolCreateInput,
    *, _r15_request: _R15Request | None = None,
) -> dict[str, Any]:
    global native_last_uid

    _r15_context = None
    if _R15_ACTIVE:
        # Internal aliases and prepared routes MUST NOT bypass the journal.
        _r15_context = _r15_validate_create_request(
            _r15_request, payload, CONFIG_PATH, DB_PATH)

    state = get_station_state()

    if payload.associate_detected_tags:
        left_uid = state.get("left_uid")
        right_uid = state.get("right_uid")
    else:
        # Workflow HMI réel :
        # création de la fiche AVANT présentation des tags.
        left_uid = None
        right_uid = None

    if (
        left_uid
        and right_uid
        and left_uid == right_uid
    ):
        raise HTTPException(
            status_code=409,
            detail=(
                "Le même UID est détecté "
                "des deux côtés."
            ),
        )

    detected_tags = [
        ("left", left_uid),
        ("right", right_uid),
    ]

    # Il faut empêcher la création avant l'appel Bambuddy
    # lorsqu'un UID est déjà attribué localement.
    for side, uid in detected_tags:
        if not uid:
            continue

        existing = resolve_uid(uid)

        if existing:
            raise HTTPException(
                status_code=409,
                detail=(
                    f"Le tag {side} {uid} est déjà "
                    f"associé à la bobine "
                    f"#{existing['spool_id']}."
                ),
            )

    if payload.queue_nfc_write:
        pending_write = _w3_pending_write_payload_dict()

        if pending_write is not None:
            raise HTTPException(
                status_code=409,
                detail=(
                    "Un encodage NFC est déjà en cours "
                    f"pour la bobine "
                    f"#{pending_write.get('spool_id')}."
                ),
            )

    gross_weight: float | None = None

    if payload.use_station_weight:
        if state.get("weight_g") is None:
            raise HTTPException(
                status_code=409,
                detail=(
                    "La station ne possède aucune mesure."
                ),
            )

        if not state.get("stable"):
            raise HTTPException(
                status_code=409,
                detail=(
                    "Le poids de la station "
                    "n'est pas encore stable."
                ),
            )

        gross_weight = float(state["weight_g"])

    elif payload.gross_weight_g is not None:
        gross_weight = float(
            payload.gross_weight_g
        )

    material = (
        payload.material or ""
    ).strip() or "UNKNOWN"

    brand = (
        payload.brand or ""
    ).strip() or None

    subtype = (
        payload.subtype or ""
    ).strip() or None

    color_name = (
        payload.color_name or ""
    ).strip() or None

    rgba_raw = (
        payload.rgba or ""
    ).strip()

    rgba: str | None = None

    if rgba_raw:
        rgba_raw = rgba_raw.removeprefix("#")

        if len(rgba_raw) == 6:
            rgba_raw += "FF"

        if not re.fullmatch(
            r"[0-9A-Fa-f]{8}",
            rgba_raw,
        ):
            raise HTTPException(
                status_code=422,
                detail=(
                    "Le code couleur doit être au format "
                    "#RRGGBB ou RRGGBBAA."
                ),
            )

        rgba = rgba_raw.upper()

    slicer_name = (
        payload.slicer_filament_name or ""
    ).strip() or None

    storage_location = (
        payload.storage_location or ""
    ).strip() or None

    note = (
        payload.note or ""
    ).strip() or None

    remaining_g: float | None = None
    weight_used = 0.0

    if gross_weight is not None:
        net_measured = max(
            0.0,
            gross_weight - payload.core_weight,
        )

        remaining_g = min(
            float(payload.label_weight),
            net_measured,
        )

        weight_used = max(
            0.0,
            float(payload.label_weight)
            - remaining_g,
        )

    if material == "UNKNOWN":
        automatic_note = (
            "Fiche créée par Wylyn3D Station "
            "avec informations à compléter."
        )

        note = (
            f"{note} — {automatic_note}"
            if note
            else automatic_note
        )

    primary_uid = left_uid or right_uid

    bambuddy_payload: dict[str, Any] = {
        "material": material,
        "label_weight": payload.label_weight,
        "core_weight": payload.core_weight,
        "weight_used": round(
            weight_used,
            2,
        ),
        # Le stock existant au moment de l'ajout
        # ne doit pas être compté comme consommation
        # réalisée par Bambuddy.
        "weight_used_baseline": round(
            weight_used,
            2,
        ),
        "weight_locked": False,
        "data_origin": "wylyn3d-station",
    }

    optional_values = {
        "brand": brand,
        "subtype": subtype,
        "color_name": color_name,
        "rgba": rgba,
        "slicer_filament_name": slicer_name,
        "storage_location": storage_location,
        "note": note,
    }

    for field, value in optional_values.items():
        if value is not None:
            bambuddy_payload[field] = value

    if primary_uid:
        bambuddy_payload["tag_uid"] = primary_uid
        bambuddy_payload["tag_type"] = (
            payload.tag_type
        )

    if gross_weight is not None:
        bambuddy_payload["last_scale_weight"] = int(
            round(gross_weight)
        )
        bambuddy_payload["last_weighed_at"] = (
            utc_now()
        )

    if _R15_ACTIVE:
        assert _r15_context is not None  # validated before any remote action
        async def _r15_send_once(data: dict[str, Any]) -> Any:
            return await bambuddy_request("POST", "/api/v1/inventory/spools", data)

        async def _r15_get_spool(spool_id: int) -> Any:
            return await bambuddy_request("GET", f"/api/v1/inventory/spools/{spool_id}")

        result = await _r15_execute_guarded_create(
            ledger=_R15_LEDGER,
            key=_r15_context[0],
            principal_hash=_r15_context[1],
            outgoing_payload=bambuddy_payload,
            send_once=_r15_send_once,
            get_spool=_r15_get_spool,
        )
        # No NFC, scale, tag alias, or prepared-state side effects in R15.
        return {
            "status": result["decision"],
            "spool_id": result["spool_id"],
            "spool": result["spool"],
            "nfc_write": None,
            "calculation": {
                "gross_weight_g": None,
                "core_weight_g": payload.core_weight,
                "nominal_weight_g": payload.label_weight,
                "remaining_g": None,
                "weight_used_g": 0.0,
            },
            "tags": {"primary_uid": None, "left": None, "right": None},
            "incomplete": material == "UNKNOWN",
        }

    try:
        created = await bambuddy_request(
            "POST",
            "/api/v1/inventory/spools",
            bambuddy_payload,
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=(
                "Bambuddy a refusé la création : "
                f"{exc}"
            ),
        ) from exc

    if not isinstance(created, dict):
        raise HTTPException(
            status_code=502,
            detail=(
                "Réponse Bambuddy inattendue "
                "après la création."
            ),
        )

    spool_id = created.get("id")

    if not spool_id:
        raise HTTPException(
            status_code=502,
            detail=(
                "Bambuddy a créé une réponse "
                "sans identifiant de bobine."
            ),
        )

    try:
        with connect_db() as connection:
            for side, uid in detected_tags:
                if not uid:
                    continue

                connection.execute(
                    """
                    INSERT INTO tag_aliases (
                        uid,
                        spool_id,
                        side,
                        created_at
                    )
                    VALUES (?, ?, ?, ?)
                    """,
                    (
                        uid,
                        int(spool_id),
                        side,
                        utc_now(),
                    ),
                )

            connection.commit()

    except Exception as exc:
        # Éviter une bobine orpheline dans Bambuddy
        # si l'enregistrement local échoue.
        with contextlib.suppress(Exception):
            await bambuddy_request(
                "DELETE",
                (
                    "/api/v1/inventory/spools/"
                    f"{spool_id}"
                ),
            )

        raise HTTPException(
            status_code=500,
            detail=(
                "La bobine a été annulée car "
                "l'association des tags a échoué : "
                f"{exc}"
            ),
        ) from exc

    # Force la republication du tag vers
    # l'interface SpoolBuddy native.
    native_last_uid = None

    aliases = {
        "left": (
            resolve_uid(left_uid)
            if left_uid
            else None
        ),
        "right": (
            resolve_uid(right_uid)
            if right_uid
            else None
        ),
    }

    current_state = get_station_state()

    nfc_write: dict[str, Any] | None = None

    if payload.queue_nfc_write:
        try:
            queued = await bambuddy_request(
                "POST",
                "/api/v1/spoolbuddy/nfc/write-tag",
                {
                    "device_id": SPOOLBUDDY_DEVICE_ID,
                    "spool_id": int(spool_id),
                },
            )

            nfc_write = (
                queued
                if isinstance(queued, dict)
                else {"status": "queued"}
            )

            # Prépare la session GAUCHE / DROITE du Bridge.
            _w3_dual_session(int(spool_id))

        except Exception as exc:
            # Si l'armement échoue après création, on revient
            # à l'état précédent : pas de bobine orpheline.
            with contextlib.suppress(Exception):
                await bambuddy_request(
                    "POST",
                    (
                        "/api/v1/spoolbuddy/devices/"
                        f"{SPOOLBUDDY_DEVICE_ID}/cancel-write"
                    ),
                )

            with contextlib.suppress(Exception):
                with connect_db() as connection:
                    connection.execute(
                        "DELETE FROM tag_aliases "
                        "WHERE spool_id = ?",
                        (int(spool_id),),
                    )
                    connection.commit()

            with contextlib.suppress(Exception):
                await bambuddy_request(
                    "DELETE",
                    (
                        "/api/v1/inventory/spools/"
                        f"{spool_id}"
                    ),
                )

            raise HTTPException(
                status_code=502,
                detail=(
                    "La bobine a été annulée car "
                    "l'encodage NFC n'a pas pu être armé : "
                    f"{exc}"
                ),
            ) from exc

    await broadcast(
        "tag_aliases",
        {
            "spool_id": spool_id,
            **aliases,
        },
    )

    await broadcast(
        "state",
        current_state,
    )

    return {
        "status": "created",
        "spool_id": int(spool_id),
        "spool": created,
        "nfc_write": nfc_write,
        "calculation": {
            "gross_weight_g": gross_weight,
            "core_weight_g": payload.core_weight,
            "nominal_weight_g": payload.label_weight,
            "remaining_g": (
                round(remaining_g, 2)
                if remaining_g is not None
                else None
            ),
            "weight_used_g": round(
                weight_used,
                2,
            ),
        },
        "tags": {
            "primary_uid": primary_uid,
            "left": aliases["left"],
            "right": aliases["right"],
        },
        "incomplete": material == "UNKNOWN",
    }



# WYLYN3D_VERIFIED_UID_REBIND_V1

async def _w3_rebind_verified_dual_tags(
    *,
    spool_id: int,
    left_uid: str | None,
    right_uid: str | None,
) -> dict[str, Any]:
    """
    Reaffecte uniquement les UID qui viennent d'etre ecrits
    puis relus physiquement.

    Le nom historique est conserve pour ne pas casser les
    appelants, mais cette fonction accepte maintenant 1 ou 2 tags.
    """
    clean_left = (
        normalize_uid(left_uid)
        if left_uid
        else None
    )

    clean_right = (
        normalize_uid(right_uid)
        if right_uid
        else None
    )

    if (
        clean_left
        and clean_right
        and clean_left == clean_right
    ):
        raise HTTPException(
            status_code=409,
            detail=(
                "Les deux côtés ne peuvent pas "
                "utiliser le même UID."
            ),
        )

    requested = [
        (side, uid)
        for side, uid in (
            ("left", clean_left),
            ("right", clean_right),
        )
        if uid
    ]

    session = _w3_dual_session(spool_id)

    required_tags = int(
        session.get("required_tags") or 2
    )

    if len(requested) != required_tags:
        raise HTTPException(
            status_code=409,
            detail=(
                f"{required_tags} preuve(s) NFC attendue(s), "
                f"{len(requested)} reçue(s)."
            ),
        )

    await w3_nfc_authoritative.before_commit(
        spool_id,
        clean_left,
        clean_right,
    )

    now = utc_now()

    with connect_db() as connection:
        connection.execute("BEGIN IMMEDIATE")

        displaced = connection.execute(
            """
            SELECT uid, spool_id, side
            FROM tag_aliases
            WHERE uid IN (?, ?)
               OR (
                    spool_id = ?
                    AND side IN ('left', 'right')
               )
            """,
            (
                clean_left,
                clean_right,
                spool_id,
            ),
        ).fetchall()

        connection.execute(
            """
            DELETE FROM tag_aliases
            WHERE uid IN (?, ?)
               OR (
                    spool_id = ?
                    AND side IN ('left', 'right')
               )
            """,
            (
                clean_left,
                clean_right,
                spool_id,
            ),
        )

        for side, uid in requested:
            connection.execute(
                """
                INSERT INTO tag_aliases (
                    uid,
                    spool_id,
                    side,
                    created_at
                )
                VALUES (?, ?, ?, ?)
                """,
                (
                    uid,
                    spool_id,
                    side,
                    now,
                ),
            )

        table_names = {
            str(row["name"])
            for row in connection.execute(
                """
                SELECT name
                FROM sqlite_master
                WHERE type = 'table'
                  AND name IN (
                      'w3_uid_cache_meta',
                      'w3_uid_spool_cache'
                  )
                """
            ).fetchall()
        }

        cache_ready = {
            "w3_uid_cache_meta",
            "w3_uid_spool_cache",
        }.issubset(table_names)

        if cache_ready:
            connection.execute(
                """
                INSERT OR IGNORE INTO w3_uid_cache_meta (
                    singleton,
                    revision
                )
                VALUES (1, 0)
                """
            )

            revision_row = connection.execute(
                """
                SELECT revision
                FROM w3_uid_cache_meta
                WHERE singleton = 1
                """
            ).fetchone()

            revision = (
                int(revision_row["revision"])
                if revision_row is not None
                else 0
            )

            revision_changed = False

            requested_uids = {
                uid
                for _, uid in requested
            }

            displaced_uids = {
                str(row["uid"])
                for row in displaced
            }

            # Les anciennes associations de la bobine cible,
            # ou les tags deplaces, deviennent inactives.
            for stale_uid in sorted(
                displaced_uids - requested_uids
            ):
                stale_row = connection.execute(
                    """
                    SELECT active
                    FROM w3_uid_spool_cache
                    WHERE uid = ?
                    """,
                    (stale_uid,),
                ).fetchone()

                if (
                    stale_row is None
                    or int(stale_row["active"]) == 0
                ):
                    continue

                revision += 1
                revision_changed = True

                connection.execute(
                    """
                    UPDATE w3_uid_spool_cache
                    SET
                        active = 0,
                        revision = ?,
                        updated_at = ?
                    WHERE uid = ?
                    """,
                    (
                        revision,
                        now,
                        stale_uid,
                    ),
                )

            for side, uid in requested:
                current = connection.execute(
                    """
                    SELECT spool_id, side, active
                    FROM w3_uid_spool_cache
                    WHERE uid = ?
                    """,
                    (uid,),
                ).fetchone()

                if (
                    current is not None
                    and int(current["spool_id"]) == spool_id
                    and str(current["side"] or "") == side
                    and int(current["active"]) == 1
                ):
                    continue

                revision += 1
                revision_changed = True

                connection.execute(
                    """
                    INSERT INTO w3_uid_spool_cache (
                        uid,
                        spool_id,
                        side,
                        source,
                        revision,
                        active,
                        updated_at
                    )
                    VALUES (?, ?, ?, ?, ?, 1, ?)
                    ON CONFLICT(uid) DO UPDATE SET
                        spool_id = excluded.spool_id,
                        side = excluded.side,
                        source = excluded.source,
                        revision = excluded.revision,
                        active = 1,
                        updated_at = excluded.updated_at
                    """,
                    (
                        uid,
                        spool_id,
                        side,
                        "verified_rebind",
                        revision,
                        now,
                    ),
                )

            if revision_changed:
                connection.execute(
                    """
                    UPDATE w3_uid_cache_meta
                    SET revision = ?
                    WHERE singleton = 1
                    """,
                    (revision,),
                )

        connection.commit()

    result = {
        "spool_id": spool_id,
        "left": (
            resolve_uid(clean_left)
            if clean_left
            else None
        ),
        "right": (
            resolve_uid(clean_right)
            if clean_right
            else None
        ),
        "tag_count": len(requested),
        "verified_rebind": True,
    }

    await broadcast(
        "tag_aliases",
        result,
    )

    print(
        "[W3 NFC] UID verifie(s) reaffecte(s) : "
        f"spool={spool_id} "
        f"left={clean_left} "
        f"right={clean_right}"
    )

    return result


@app.post("/api/tags/link")
async def link_tags(
    payload: LinkTagsInput,
) -> dict[str, Any]:
    left_uid = (
        normalize_uid(payload.left_uid)
        if payload.left_uid
        else None
    )

    right_uid = (
        normalize_uid(payload.right_uid)
        if payload.right_uid
        else None
    )

    if not left_uid and not right_uid:
        raise HTTPException(
            status_code=400,
            detail="Aucun UID fourni.",
        )

    if (
        left_uid
        and right_uid
        and left_uid == right_uid
    ):
        raise HTTPException(
            status_code=409,
            detail=(
                "Les deux côtés ne peuvent pas "
                "utiliser le même UID."
            ),
        )

    requested = [
        ("left", left_uid),
        ("right", right_uid),
    ]

    with connect_db() as connection:
        for side, uid in requested:
            if not uid:
                continue

            existing = connection.execute(
                """
                SELECT spool_id, side
                FROM tag_aliases
                WHERE uid = ?
                """,
                (uid,),
            ).fetchone()

            if (
                existing
                and existing["spool_id"]
                != payload.spool_id
            ):
                raise HTTPException(
                    status_code=409,
                    detail=(
                        f"L'UID {uid} est déjà lié "
                        f"à la bobine "
                        f"{existing['spool_id']}."
                    ),
                )

        for side, uid in requested:
            if not uid:
                continue

            connection.execute(
                """
                DELETE FROM tag_aliases
                WHERE spool_id = ?
                  AND side = ?
                """,
                (
                    payload.spool_id,
                    side,
                ),
            )

            connection.execute(
                """
                DELETE FROM tag_aliases
                WHERE uid = ?
                """,
                (uid,),
            )

            connection.execute(
                """
                INSERT INTO tag_aliases (
                    uid,
                    spool_id,
                    side,
                    created_at
                )
                VALUES (?, ?, ?, ?)
                """,
                (
                    uid,
                    payload.spool_id,
                    side,
                    utc_now(),
                ),
            )

        connection.commit()

    result = {
        "spool_id": payload.spool_id,
        "left": resolve_uid(left_uid),
        "right": resolve_uid(right_uid),
    }

    await broadcast(
        "tag_aliases",
        result,
    )

    return result



# WYLYN3D_TAG_RELEASE_V1
#
# Libere un UID apres effacement physique verifie par la station.
# Ne supprime et ne modifie jamais la bobine Bambuddy.
#
# Nettoyage actif :
# - tag_aliases
# - w3_external_tag_aliases
# - w3_tag_metadata
# - w3_nfc_1831_tx
# - w3_uid_spool_cache -> tombstone active=0 + revision
#
# Historique conserve :
# - w3_nfc_1831_weights
# - dual_tag_write_sessions


class W3TagReleaseInput(BaseModel):
    uid: str



# WYLYN3D_TAG_RELEASE_TX_GUARD_V1
#
# Une transaction NFC "prepared" est une reservation active :
# Maintenance NFC ne doit ni effacer physiquement le tag,
# ni supprimer cette reservation.
def _w3_tag_release_prepared_tx(
    uid: str,
) -> dict[str, Any] | None:

    with connect_db() as connection:
        table_exists = connection.execute(
            """
            SELECT 1
            FROM sqlite_master
            WHERE type = 'table'
              AND name = 'w3_nfc_1831_tx'
            LIMIT 1
            """
        ).fetchone()

        if table_exists is None:
            return None

        row = connection.execute(
            """
            SELECT
                uid,
                spool_id,
                side,
                verified,
                state
            FROM w3_nfc_1831_tx
            WHERE uid = ?
              AND state = 'prepared'
            LIMIT 1
            """,
            (uid,),
        ).fetchone()

    return dict(row) if row is not None else None


def _w3_tag_release_assert_not_reserved(
    uid: str,
) -> None:

    tx = _w3_tag_release_prepared_tx(uid)

    if tx is None:
        return

    raise HTTPException(
        status_code=409,
        detail={
            "message": (
                "Tag reserve par une ecriture NFC en cours. "
                "Effacement/liberation refuse."
            ),
            "uid": uid,
            "spool_id": int(tx["spool_id"]),
            "side": tx["side"],
            "verified": bool(tx["verified"]),
            "state": tx["state"],
        },
    )


# P28J_BAMBUDDY_130_R1: pending Bambuddy write_tag may precede a
# durable 'prepared' NFC transaction. A release cannot safely proceed.
def _w3_tag_release_assert_no_pending_write() -> None:
    if native_status.get("pending_command") == "write_tag":
        payload = native_status.get("pending_write_payload")
        spool_id = None
        if isinstance(payload, dict):
            spool_id = payload.get("spool_id")
        raise HTTPException(
            status_code=409,
            detail={
                "message": "Encodage Bambuddy en attente. Liberation NFC suspendue.",
                "spool_id": spool_id,
            },
        )


# WYLYN3D_TAG_RELEASE_CHECK_V1
#
# Inspection strictement READ-ONLY avant toute opération physique.
# Une absence d'association n'est déclarée que si le Bridge ET
# l'inventaire Bambuddy ont tous deux été consultés avec succès.
@app.post("/api/tags/release-check")
async def release_tag_check(
    payload: W3TagReleaseInput,
) -> dict[str, Any]:

    try:
        uid = normalize_uid(payload.uid)
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail=str(exc),
        ) from exc

    # WYLYN3D_TAG_RELEASE_TX_GUARD_V1
    _w3_tag_release_assert_not_reserved(uid)
    _w3_tag_release_assert_no_pending_write()
    with connect_db() as _w3_guard_db:
        _w3_uid_guard.assert_not_releasing(_w3_guard_db, uid)

    # Source 1 : associations locales Wylyn3D (NFC modifiable et externe RO).
    local_alias = resolve_uid(uid)
    external_alias = resolve_external_uid(uid)

    # Source 2 : tag_uid natif Bambuddy.
    # Si Bambuddy n'est pas joignable, on REFUSE de conclure
    # qu'un tag est libre.
    try:
        data = await bambuddy_get(
            ["/api/v1/inventory/spools?include_archived=true"]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=503,
            detail=(
                "Impossible de verifier l'inventaire Bambuddy. "
                "Effacement NFC suspendu."
            ),
        ) from exc

    spools = _w3_spool_list_safety(data)

    if not isinstance(spools, list):
        raise HTTPException(
            status_code=502,
            detail=(
                "Inventaire Bambuddy illisible. "
                "Effacement NFC suspendu."
            ),
        )

    owners: dict[int, dict[str, Any]] = {}

    # Précharge les informations Bambuddy pour les propriétaires
    # trouvés localement.
    spool_by_id: dict[int, dict[str, Any]] = {}

    for spool in spools:
        try:
            spool_id = int(spool.get("id") or 0)
        except Exception:
            continue

        if spool_id <= 0:
            continue

        spool_by_id[spool_id] = spool

        raw_tag_uid = spool.get("tag_uid")
        native_match = False

        if raw_tag_uid:
            try:
                native_match = (
                    normalize_uid(raw_tag_uid) == uid
                )
            except Exception:
                native_match = False

        if not native_match:
            continue

        owners[spool_id] = {
            "spool_id": spool_id,
            "brand": spool.get("brand"),
            "material": spool.get("material"),
            "color_name": spool.get("color_name"),
            "archived_at": spool.get("archived_at"),
            "tray_uuid": spool.get("tray_uuid"),
            "native_tag_uid": True,
            "bridge_alias": False,
            "bridge_side": None,
            "bridge_external_alias": False,
            "external_read_only": False,
        }

    # Fusionne l'association Bridge éventuelle avec les données
    # de la même bobine Bambuddy.
    if local_alias:
        try:
            spool_id = int(local_alias.get("spool_id") or 0)
        except Exception:
            spool_id = 0

        if spool_id > 0:
            spool = spool_by_id.get(spool_id, {})

            owner = owners.setdefault(
                spool_id,
                {
                    "spool_id": spool_id,
                    "brand": spool.get("brand"),
                    "material": spool.get("material"),
                    "color_name": spool.get("color_name"),
                    "archived_at": spool.get("archived_at"),
                    "tray_uuid": spool.get("tray_uuid"),
                    "native_tag_uid": False,
                    "bridge_alias": False,
                    "bridge_side": None,
                    "bridge_external_alias": False,
                    "external_read_only": False,
                },
            )

            owner["bridge_alias"] = True
            owner["bridge_side"] = local_alias.get("side")

    if external_alias:
        try:
            external_spool = int(external_alias.get("spool_id") or 0)
        except (TypeError, ValueError):
            external_spool = 0
        if external_spool <= 0:
            raise HTTPException(502, "Proprietaire externe NFC incoherent.")
        spool = spool_by_id.get(external_spool, {})
        owner = owners.setdefault(
            external_spool,
            {
                "spool_id": external_spool,
                "brand": spool.get("brand"),
                "material": spool.get("material"),
                "color_name": spool.get("color_name"),
                "archived_at": spool.get("archived_at"),
                "tray_uuid": spool.get("tray_uuid"),
                "native_tag_uid": False,
                "bridge_alias": False,
                "bridge_side": None,
                "bridge_external_alias": False,
                "external_read_only": False,
            },
        )
        owner["bridge_external_alias"] = True
        owner["external_read_only"] = bool(external_alias.get("read_only"))

    owner_list = [
        owners[key]
        for key in sorted(owners)
    ]

    return {
        "uid": uid,
        "assigned": bool(owner_list),
        "needs_confirmation": bool(owner_list),
        "owners": owner_list,

        # tray_uuid est informatif uniquement.
        # Il ne bloque PAS la récupération du tag.
        "tray_uuid_present": any(
            bool(owner.get("tray_uuid"))
            for owner in owner_list
        ),

        # This field is only a preflight verdict. A tag with an owner needs
        # explicit on-device confirmation before physical erasure.
        "safe_to_physically_erase": not bool(owner_list) and not bool(
            external_alias and external_alias.get("read_only")
        ),
        "bambuddy_checked": True,
    }


@app.post("/api/tags/release")
@_w3_uid_guard.protect_release(connect_db, normalize_uid)
async def release_tag(
    payload: W3TagReleaseInput,
) -> dict[str, Any]:

    try:
        uid = normalize_uid(payload.uid)
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail=str(exc),
        ) from exc

    # WYLYN3D_TAG_RELEASE_TX_GUARD_V1
    _w3_tag_release_assert_not_reserved(uid)
    _w3_tag_release_assert_no_pending_write()

    now = utc_now()
    previous_alias = resolve_uid(uid)

    # WYLYN3D_TAG_RELEASE_NATIVE_V2
    #
    # Avant le nettoyage local, libere aussi l'association
    # tag_uid native Bambuddy si cet UID en est le propriétaire.
    #
    # On ne touche volontairement PAS a :
    # - la bobine elle-meme ;
    # - son poids / historique ;
    # - tray_uuid ;
    # - son statut archive.
    native_spool_ids: list[int] = []

    try:
        inventory_raw = await bambuddy_get(
            ["/api/v1/inventory/spools?include_archived=true"]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=503,
            detail=(
                "Impossible de verifier Bambuddy. "
                "Liberation NFC suspendue."
            ),
        ) from exc

    inventory = _w3_spool_list_safety(inventory_raw)

    if not isinstance(inventory, list):
        raise HTTPException(
            status_code=502,
            detail="Inventaire Bambuddy illisible.",
        )

    for spool in inventory:
        raw_tag_uid = spool.get("tag_uid")
        if not raw_tag_uid:
            continue

        try:
            matches = normalize_uid(raw_tag_uid) == uid
        except Exception:
            matches = False

        if not matches:
            continue

        try:
            spool_id = int(spool.get("id") or 0)
        except Exception:
            spool_id = 0

        if spool_id > 0:
            native_spool_ids.append(spool_id)

    native_spool_ids = sorted(set(native_spool_ids))

    # Un UID natif ne devrait jamais appartenir à plusieurs bobines.
    # Dans ce cas, aucune modification automatique.
    if len(native_spool_ids) > 1:
        raise HTTPException(
            status_code=409,
            detail={
                "message": (
                    "UID associe a plusieurs bobines Bambuddy. "
                    "Intervention requise."
                ),
                "uid": uid,
                "spool_ids": native_spool_ids,
            },
        )

    if native_spool_ids:
        native_spool_id = native_spool_ids[0]

        # Recheck before the remote mutation. This narrows the race window,
        # but a durable UID reservation is still required in a later phase.
        _w3_tag_release_assert_not_reserved(uid)
        _w3_tag_release_assert_no_pending_write()
        # R2: persist remote_started BEFORE contacting Bambuddy. Ambiguous
        # network outcomes must preserve a durable needs_review reservation.
        _w3_uid_guard.mark_remote_started(connect_db, uid)
        try:
            await bambuddy_request(
                "PATCH",
                f"/api/v1/inventory/spools/{native_spool_id}",
                {
                    "tag_uid": None,
                },
            )
        except Exception as exc:
            raise HTTPException(
                status_code=502,
                detail={
                    "message": (
                        "Impossible de liberer le tag "
                        "dans Bambuddy."
                    ),
                    "uid": uid,
                    "spool_id": native_spool_id,
                    "error": str(exc),
                },
            ) from exc

        # Verification obligatoire : ne jamais annoncer LIBERE
        # uniquement parce que le PATCH a répondu 200.
        try:
            verify_raw = await bambuddy_get(
                ["/api/v1/inventory/spools?include_archived=true"]
            )
            verify_inventory = _w3_spool_list_safety(verify_raw)
        except Exception as exc:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Tag modifie dans Bambuddy mais "
                    "verification impossible."
                ),
            ) from exc

        still_owned = []

        if isinstance(verify_inventory, list):
            for spool in verify_inventory:
                raw_tag_uid = spool.get("tag_uid")
                if not raw_tag_uid:
                    continue

                try:
                    matches = normalize_uid(raw_tag_uid) == uid
                except Exception:
                    matches = False

                if matches:
                    try:
                        still_owned.append(
                            int(spool.get("id") or 0)
                        )
                    except Exception:
                        pass

        still_owned = [
            spool_id
            for spool_id in still_owned
            if spool_id > 0
        ]

        if still_owned:
            raise HTTPException(
                status_code=502,
                detail={
                    "message": (
                        "Bambuddy conserve encore cet UID "
                        "apres liberation."
                    ),
                    "uid": uid,
                    "spool_ids": still_owned,
                },
            )


    result: dict[str, Any] = {
        "status": "released",
        "uid": uid,
        "previous_alias": previous_alias,
        "tag_aliases_deleted": 0,
        "external_aliases_deleted": 0,
        "metadata_deleted": 0,
        "tx_deleted": 0,
        "cache_tombstoned": False,
        "cache_revision": None,
        "bambuddy_modified": False,
    }

    with connect_db() as connection:
        connection.execute("BEGIN IMMEDIATE")

        table_names = {
            str(row["name"])
            for row in connection.execute(
                """
                SELECT name
                FROM sqlite_master
                WHERE type = 'table'
                """
            ).fetchall()
        }

        cursor = connection.execute(
            "DELETE FROM tag_aliases WHERE uid = ?",
            (uid,),
        )
        result["tag_aliases_deleted"] = cursor.rowcount

        if "w3_external_tag_aliases" in table_names:
            cursor = connection.execute(
                "DELETE FROM w3_external_tag_aliases WHERE uid = ?",
                (uid,),
            )
            result["external_aliases_deleted"] = cursor.rowcount

        if "w3_tag_metadata" in table_names:
            cursor = connection.execute(
                "DELETE FROM w3_tag_metadata WHERE uid = ?",
                (uid,),
            )
            result["metadata_deleted"] = cursor.rowcount

        if "w3_nfc_1831_tx" in table_names:
            # WYLYN3D_TAG_RELEASE_TX_RACE_GUARD_V1
            #
            # Dernier contrôle sous BEGIN IMMEDIATE :
            # même en cas de course entre le preflight et la libération,
            # une reservation active ne sera jamais détruite.
            prepared_tx = connection.execute(
                """
                SELECT spool_id, side, verified
                FROM w3_nfc_1831_tx
                WHERE uid = ?
                  AND state = 'prepared'
                LIMIT 1
                """,
                (uid,),
            ).fetchone()

            if prepared_tx is not None:
                connection.rollback()

                raise HTTPException(
                    status_code=409,
                    detail={
                        "message": (
                            "Reservation NFC apparue pendant la liberation. "
                            "Transaction preservee."
                        ),
                        "uid": uid,
                        "spool_id": int(
                            prepared_tx["spool_id"]
                        ),
                        "side": prepared_tx["side"],
                        "verified": bool(
                            prepared_tx["verified"]
                        ),
                    },
                )

            cursor = connection.execute(
                """
                DELETE FROM w3_nfc_1831_tx
                WHERE uid = ?
                  AND state <> 'prepared'
                """,
                (uid,),
            )
            result["tx_deleted"] = cursor.rowcount

        cache_ready = {
            "w3_uid_cache_meta",
            "w3_uid_spool_cache",
        }.issubset(table_names)

        if cache_ready:
            connection.execute(
                """
                INSERT OR IGNORE INTO w3_uid_cache_meta (
                    singleton,
                    revision
                )
                VALUES (1, 0)
                """
            )

            revision_row = connection.execute(
                """
                SELECT revision
                FROM w3_uid_cache_meta
                WHERE singleton = 1
                """
            ).fetchone()

            revision = (
                int(revision_row["revision"])
                if revision_row is not None
                else 0
            )

            cache_row = connection.execute(
                """
                SELECT active
                FROM w3_uid_spool_cache
                WHERE uid = ?
                """,
                (uid,),
            ).fetchone()

            if (
                cache_row is not None
                and int(cache_row["active"]) != 0
            ):
                revision += 1

                connection.execute(
                    """
                    UPDATE w3_uid_spool_cache
                    SET
                        active = 0,
                        revision = ?,
                        updated_at = ?
                    WHERE uid = ?
                    """,
                    (revision, now, uid),
                )

                connection.execute(
                    """
                    UPDATE w3_uid_cache_meta
                    SET revision = ?
                    WHERE singleton = 1
                    """,
                    (revision,),
                )

                result["cache_tombstoned"] = True

            result["cache_revision"] = revision

        connection.commit()

    result["resolved_after_release"] = resolve_uid(uid)
    result["bambuddy_modified"] = bool(native_spool_ids)
    result["bambuddy_spool_ids"] = native_spool_ids

    await broadcast(
        "tag_aliases",
        {
            "released_uid": uid,
            "alias": None,
        },
    )

    print(
        "[W3 NFC] UID libere : "
        f"uid={uid} "
        f"previous={previous_alias}"
    )

    return result


@app.get("/api/tags/resolve/{uid}")
async def resolve_tag(
    uid: str,
) -> dict[str, Any]:
    try:
        normalized = normalize_uid(uid)
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail=str(exc),
        ) from exc

    alias = resolve_uid(normalized)

    if not alias:
        raise HTTPException(
            status_code=404,
            detail="UID non associé.",
        )

    return alias



# WYLYN3D_PRODUCT_OPTIONS_V3_FACETED_FAVORITES
_PRODUCT_SPLIT_FAMILIES = {
    "PLA", "PETG", "TPU", "ABS", "ASA", "PC",
    "PA", "PP", "PVA", "PCTG", "HIPS", "POM",
}


def _product_clean(value: Any) -> str:
    if value is None:
        return ""
    return str(value).strip()


def _product_norm(value: Any) -> str:
    return _product_clean(value).casefold()


def _product_split_material(raw: Any) -> tuple[str, str]:
    value = _product_clean(raw)
    if not value:
        return "", ""
    first, sep, rest = value.partition(" ")
    if sep and first.upper() in _PRODUCT_SPLIT_FAMILIES and rest.strip():
        return first, rest.strip()
    return value, ""


def _product_favorite_key(
    brand: Any,
    material: Any,
    subtype: Any,
    color_name: Any,
    color_hex: Any = "",
) -> str:
    return "\x1f".join((
        _product_norm(brand),
        _product_norm(material),
        _product_norm(subtype),
        _product_norm(color_name),
        _product_norm(color_hex).lstrip("#"),
    ))


def _product_favorites_rows() -> list[dict[str, Any]]:
    with connect_db() as connection:
        rows = connection.execute(
            """
            SELECT favorite_key, brand, material, subtype,
                   color_name, color_hex, created_at
            FROM w3_product_favorites
            ORDER BY brand COLLATE NOCASE,
                     material COLLATE NOCASE,
                     subtype COLLATE NOCASE,
                     color_name COLLATE NOCASE
            """
        ).fetchall()
    return [dict(row) for row in rows]


def _product_build_variants(
    colors: list[Any],
    spools: list[Any],
) -> list[dict[str, str]]:
    variants: dict[str, dict[str, str]] = {}

    def add(
        brand: Any,
        material: Any,
        subtype: Any,
        color_name: Any,
        color_hex: Any,
    ) -> None:
        b = _product_clean(brand)
        m = _product_clean(material)
        st = _product_clean(subtype)
        cn = _product_clean(color_name)
        ch = _product_clean(color_hex)
        if not (b and m and cn):
            return
        key = _product_favorite_key(b, m, st, cn, ch)
        current = variants.get(key)
        if current is None or (not current.get("color_hex") and ch):
            variants[key] = {
                "key": key,
                "brand": b,
                "material": m,
                "subtype": st,
                "color_name": cn,
                "color_hex": ch,
            }

    for row in colors:
        if not isinstance(row, dict):
            continue
        material, subtype = _product_split_material(row.get("material"))
        add(
            row.get("manufacturer"),
            material,
            subtype,
            row.get("color_name"),
            row.get("hex_color"),
        )

    # Les bobines Bambuddy complètent les variantes historiques/personnalisées.
    for row in spools:
        if not isinstance(row, dict):
            continue
        rgba = _product_clean(row.get("rgba"))
        color_hex = "#" + rgba[:6] if len(rgba) >= 6 else ""
        add(
            row.get("brand"),
            row.get("material"),
            row.get("subtype"),
            row.get("color_name"),
            color_hex,
        )

    return list(variants.values())


def _product_variant_matches(
    row: dict[str, str],
    *,
    brand: str = "",
    material: str = "",
    subtype: str = "",
    color: str = "",
    skip: str = "",
) -> bool:
    checks = {
        "brand": (row.get("brand", ""), brand),
        "material": (row.get("material", ""), material),
        "subtype": (row.get("subtype", ""), subtype),
        "color": (row.get("color_name", ""), color),
    }
    for name, (actual, wanted) in checks.items():
        if name == skip or not wanted:
            continue
        if _product_norm(actual) != _product_norm(wanted):
            return False
    return True


def _product_facet_strings(
    variants: list[dict[str, str]],
    field: str,
    **filters: str,
) -> list[str]:
    values = {
        _product_clean(row.get(field))
        for row in variants
        if _product_variant_matches(row, skip={
            "brand": "brand",
            "material": "material",
            "subtype": "subtype",
            "color_name": "color",
        }[field], **filters)
        and _product_clean(row.get(field))
    }
    return sorted(values, key=str.casefold)


def _product_facet_colors(
    variants: list[dict[str, str]],
    **filters: str,
) -> list[dict[str, Any]]:
    seen: set[tuple[str, str]] = set()
    items: list[dict[str, Any]] = []
    for row in variants:
        if not _product_variant_matches(row, skip="color", **filters):
            continue
        name = _product_clean(row.get("color_name"))
        color_hex = _product_clean(row.get("color_hex"))
        if not name:
            continue
        key = (name.casefold(), color_hex.upper())
        if key in seen:
            continue
        seen.add(key)
        items.append({
            "color_name": name,
            "hex_color": color_hex,
        })
    items.sort(key=lambda item: (
        _product_norm(item.get("color_name")),
        _product_norm(item.get("hex_color")),
    ))
    return items


def _product_facet_favorite_key(facet: Any, value: Any) -> str:
    facet_name = _product_norm(facet)
    clean_value = _product_clean(value)
    if facet_name not in {"brand", "material", "subtype", "color"}:
        raise ValueError("Facette favorite invalide.")
    if not clean_value:
        raise ValueError("Valeur favorite vide.")
    return _product_norm(clean_value)


def _product_facet_favorites_rows() -> list[dict[str, Any]]:
    with connect_db() as connection:
        rows = connection.execute(
            """
            SELECT facet, value_key, value, color_hex, created_at
            FROM w3_product_facet_favorites
            ORDER BY facet, value COLLATE NOCASE
            """
        ).fetchall()
    return [dict(row) for row in rows]


def _product_facet_favorite_sets() -> dict[str, set[str]]:
    result = {
        "brand": set(),
        "material": set(),
        "subtype": set(),
        "color": set(),
    }
    for row in _product_facet_favorites_rows():
        facet = _product_norm(row.get("facet"))
        if facet in result:
            result[facet].add(_product_norm(row.get("value")))
    return result


def _product_favorite_first_strings(
    values: list[str],
    favorite_keys: set[str],
) -> list[str]:
    return sorted(
        values,
        key=lambda value: (
            0 if _product_norm(value) in favorite_keys else 1,
            _product_norm(value),
        ),
    )


def _product_favorite_first_colors(
    items: list[dict[str, Any]],
    favorite_keys: set[str],
) -> list[dict[str, Any]]:
    return sorted(
        items,
        key=lambda item: (
            0 if _product_norm(item.get("color_name")) in favorite_keys else 1,
            _product_norm(item.get("color_name")),
            _product_norm(item.get("hex_color")),
        ),
    )


@app.get("/api/station/product-facet-favorites")
async def station_product_facet_favorites() -> dict[str, Any]:
    items = _product_facet_favorites_rows()
    grouped: dict[str, list[dict[str, Any]]] = {
        "brand": [], "material": [], "subtype": [], "color": []
    }
    for row in items:
        facet = _product_norm(row.get("facet"))
        if facet in grouped:
            grouped[facet].append(row)
    return {"count": len(items), "items": items, "facets": grouped}


@app.post("/api/station/product-facet-favorites/toggle")
async def station_product_facet_favorite_toggle(
    payload: ProductFacetFavoriteInput,
) -> dict[str, Any]:
    facet = _product_norm(payload.facet)
    value = _product_clean(payload.value)
    color_hex = _product_clean(payload.color_hex)
    try:
        key = _product_facet_favorite_key(facet, value)
    except ValueError as exc:
        raise HTTPException(status_code=422, detail=str(exc)) from exc

    with connect_db() as connection:
        current = connection.execute(
            """
            SELECT value_key
            FROM w3_product_facet_favorites
            WHERE facet = ? AND value_key = ?
            """,
            (facet, key),
        ).fetchone()
        if current:
            connection.execute(
                """
                DELETE FROM w3_product_facet_favorites
                WHERE facet = ? AND value_key = ?
                """,
                (facet, key),
            )
            favorite = False
        else:
            connection.execute(
                """
                INSERT INTO w3_product_facet_favorites (
                    facet, value_key, value, color_hex, created_at
                ) VALUES (?, ?, ?, ?, ?)
                """,
                (facet, key, value, color_hex, utc_now()),
            )
            favorite = True
        connection.commit()

    return {
        "favorite": favorite,
        "facet": facet,
        "value": value,
        "count": len(_product_facet_favorites_rows()),
    }


@app.get("/api/station/product-favorites")
async def station_product_favorites() -> dict[str, Any]:
    items = _product_favorites_rows()
    return {"count": len(items), "items": items}


@app.post("/api/station/product-favorites/toggle")
async def station_product_favorite_toggle(
    payload: ProductFavoriteInput,
) -> dict[str, Any]:
    brand = _product_clean(payload.brand)
    material = _product_clean(payload.material)
    subtype = _product_clean(payload.subtype)
    color_name = _product_clean(payload.color_name)
    color_hex = _product_clean(payload.color_hex)

    if not (brand and material and color_name):
        raise HTTPException(
            status_code=422,
            detail="Marque, matière et couleur sont obligatoires.",
        )

    key = _product_favorite_key(
        brand, material, subtype, color_name, color_hex
    )

    with connect_db() as connection:
        current = connection.execute(
            "SELECT favorite_key FROM w3_product_favorites WHERE favorite_key = ?",
            (key,),
        ).fetchone()
        if current:
            connection.execute(
                "DELETE FROM w3_product_favorites WHERE favorite_key = ?",
                (key,),
            )
            favorite = False
        else:
            connection.execute(
                """
                INSERT INTO w3_product_favorites (
                    favorite_key, brand, material, subtype,
                    color_name, color_hex, created_at
                ) VALUES (?, ?, ?, ?, ?, ?, ?)
                """,
                (
                    key, brand, material, subtype,
                    color_name, color_hex, utc_now(),
                ),
            )
            favorite = True
        connection.commit()

    return {
        "favorite": favorite,
        "favorite_key": key,
        "count": len(_product_favorites_rows()),
    }


@app.get("/api/station/product-options")
async def station_product_options(
    brand: str | None = None,
    material: str | None = None,
    subtype: str | None = None,
    color: str | None = None,
    color_hex: str | None = None,
    favorites_only: bool = False,
    color_offset: int | None = None,
    color_limit: int | None = None,
) -> dict[str, Any]:
    """Facettes produit bidirectionnelles + favoris indépendants par facette."""

    colors_raw = await bambuddy_get(["/api/v1/inventory/colors"])
    cores_raw = await bambuddy_get(["/api/v1/inventory/catalog"])
    spools_raw = await bambuddy_get(["/api/v1/inventory/spools"])

    colors = colors_raw if isinstance(colors_raw, list) else []
    cores = cores_raw if isinstance(cores_raw, list) else []
    spools = spools_raw if isinstance(spools_raw, list) else []

    selected_brand = _product_clean(brand)
    selected_material = _product_clean(material)
    selected_subtype = _product_clean(subtype)
    selected_color = _product_clean(color)
    selected_color_hex = _product_clean(color_hex)

    all_variants = _product_build_variants(colors, spools)
    filters = {
        "brand": selected_brand,
        "material": selected_material,
        "subtype": selected_subtype,
        "color": selected_color,
    }

    matched_variants = [
        row for row in all_variants
        if _product_variant_matches(row, **filters)
        and (
            not selected_color_hex
            or not _product_clean(row.get("color_hex"))
            or _product_norm(row.get("color_hex")).lstrip("#")
               == _product_norm(selected_color_hex).lstrip("#")
        )
    ]

    brand_list = _product_facet_strings(all_variants, "brand", **filters)
    material_list = _product_facet_strings(all_variants, "material", **filters)
    subtype_list = _product_facet_strings(all_variants, "subtype", **filters)
    color_items = _product_facet_colors(all_variants, **filters)

    favorite_sets = _product_facet_favorite_sets()
    brand_list = _product_favorite_first_strings(
        brand_list, favorite_sets["brand"]
    )
    material_list = _product_favorite_first_strings(
        material_list, favorite_sets["material"]
    )
    subtype_list = _product_favorite_first_strings(
        subtype_list, favorite_sets["subtype"]
    )
    color_items = _product_favorite_first_colors(
        color_items, favorite_sets["color"]
    )

    favorite_brand_list = [
        value for value in brand_list
        if _product_norm(value) in favorite_sets["brand"]
    ]
    favorite_material_list = [
        value for value in material_list
        if _product_norm(value) in favorite_sets["material"]
    ]
    favorite_subtype_list = [
        value for value in subtype_list
        if _product_norm(value) in favorite_sets["subtype"]
    ]
    favorite_color_items = [
        item for item in color_items
        if _product_norm(item.get("color_name")) in favorite_sets["color"]
    ]

    # P27 Station R14: explicit color pagination (240 / page).
    # Old clients without BOTH arguments retain the original full catalogue.
    paged_colors = color_offset is not None or color_limit is not None
    if paged_colors:
        if (color_offset is None or color_limit is None or
                color_offset < 0 or not (1 <= color_limit <= 240)):
            raise HTTPException(status_code=422, detail="Pagination couleurs invalide")
    color_total = len(color_items)
    response_colors = (color_items[color_offset:color_offset + color_limit]
                       if paged_colors else color_items)

    core_items: list[dict[str, Any]] = []
    for row in cores:
        if not isinstance(row, dict):
            continue
        name = _product_clean(row.get("name"))
        if not name:
            continue
        try:
            weight = int(row.get("weight"))
        except (TypeError, ValueError):
            continue
        core_items.append({
            "id": row.get("id"),
            "name": name,
            "weight": weight,
            "is_default": bool(row.get("is_default")),
        })
    core_items.sort(key=lambda item: _product_norm(item.get("name")))

    # favorites_only est conservé dans la signature uniquement pour ne pas
    # casser un ancien HMI 1.8.38 pendant la transition. En 1.8.39 les favoris
    # ne masquent plus le catalogue : ils remontent en tête des facettes.
    result = {
        "source": "Bambuddy",
        "favorites_only": False,
        "favorites_count": sum(len(values) for values in favorite_sets.values()),
        "selected_is_favorite": False,
        "brand": selected_brand or None,
        "material": selected_material or None,
        "subtype": selected_subtype or None,
        "color": selected_color or None,
        "color_hex": selected_color_hex or None,
        "counts": {
            "variants": len(matched_variants),
            "brands": len(brand_list),
            "materials": len(material_list),
            "subtypes": len(subtype_list),
            "colors": len(color_items),
            "cores": len(core_items),
        },
        "brands": brand_list,
        "materials": material_list,
        "subtypes": subtype_list,
        "colors": response_colors,
        "cores": core_items,
        "favorite_brands": favorite_brand_list,
        "favorite_materials": favorite_material_list,
        "favorite_subtypes": favorite_subtype_list,
        "favorite_colors": favorite_color_items,
    }
    if paged_colors:
        result["color_total"] = color_total
        result["color_offset"] = color_offset
    return result


@app.get("/api/w3/printers")
async def w3_web_printers() -> dict[str, Any]:
    """Inventaire public local sans secrets Bambuddy ; n'affecte pas PRINTER_ID."""
    try:
        raw = await bambuddy_get(["/api/v1/printers/", "/api/v1/printers"])
    except Exception as exc:
        raise HTTPException(status_code=502, detail="Imprimantes Bambuddy indisponibles") from exc
    if isinstance(raw, list):
        items = raw
    elif isinstance(raw, dict):
        items = next((raw[k] for k in ("printers", "items", "results", "data") if isinstance(raw.get(k), list)), [])
    else:
        items = []
    printers = []
    for row in items:
        if not isinstance(row, dict):
            continue
        try:
            pid = int(row.get("id") or row.get("printer_id"))
        except (TypeError, ValueError):
            continue
        if pid <= 0:
            continue
        printers.append({"id": pid,
                         "name": str(row.get("name") or row.get("display_name") or f"Imprimante #{pid}")[:120],
                         "model": str(row.get("model") or row.get("printer_model") or "")[:120]})
    return {"printers": printers, "bridge_default_printer_id": PRINTER_ID}


# W3_P24B_CORE_CATALOG_20261026
# Web session authorization is applied by the existing W3 web guard.
# READ-ONLY relay: Bambuddy remains the authoritative catalogue.
@app.get('/api/web/spools/core-catalog')
async def w3_p24b_web_core_catalog():
    try:
        raw = await bambuddy_get(['/api/v1/inventory/catalog'])
    except Exception as exc:
        raise HTTPException(status_code=502,
                            detail='Catalogue des bobines vides Bambuddy indisponible.') from exc
    if not isinstance(raw, list):
        raise HTTPException(status_code=502,
                            detail='Format du catalogue Bambuddy inattendu.')
    entries = []
    seen = set()
    for item in raw:
        if not isinstance(item, dict):
            continue
        rid = item.get('id')
        name = str(item.get('name') or '').strip()
        try:
            weight = int(item.get('weight'))
        except (TypeError, ValueError, OverflowError):
            continue
        if isinstance(rid, bool) or not isinstance(rid, (int, str)):
            continue
        try:
            rid = int(rid)
        except (TypeError, ValueError):
            continue
        if rid < 1 or rid in seen or not name or not 0 <= weight <= 5000:
            continue
        seen.add(rid)
        entries.append({'id':rid, 'name':name[:160], 'weight':weight,
                        'is_default':item.get('is_default') is True})
    entries.sort(key=lambda item: (item['name'].casefold(), item['weight']))
    return {'source':'Bambuddy','count':len(entries),'items':entries}


@app.get("/api/bambuddy/spools")
async def bambuddy_spools() -> Any:
    try:
        return await bambuddy_get(
            [
                "/api/v1/inventory/spools",
                "/api/v1/inventory/spools/",
            ]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=str(exc),
        ) from exc


@app.get("/api/bambuddy/queue")
async def bambuddy_queue() -> Any:
    try:
        return await bambuddy_get(
            [
                "/api/v1/queue/",
                "/api/v1/queue",
            ]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=str(exc),
        ) from exc




# WYLYN3D_SPOOL_CARD_V1
# WYLYN3D_ACTIVE_STOCK_V1

W3_EMPTY_EPSILON_G = 0.5


class W3TagMetadataInput(BaseModel):
    uid: str
    spool_id: int
    brand: str | None = None
    filament_type: str | None = None
    color_name: str | None = None
    color_hex: str | None = None
    sku: str | None = None


def ensure_w3_tag_metadata_table() -> None:
    with connect_db() as connection:
        connection.execute(
            "CREATE TABLE IF NOT EXISTS w3_tag_metadata ("
            "uid TEXT PRIMARY KEY,"
            "spool_id INTEGER NOT NULL,"
            "brand TEXT,"
            "filament_type TEXT,"
            "color_name TEXT,"
            "color_hex TEXT,"
            "sku TEXT,"
            "updated_at TEXT NOT NULL"
            ")"
        )
        connection.execute(
            "CREATE INDEX IF NOT EXISTS idx_w3_tag_metadata_spool "
            "ON w3_tag_metadata (spool_id)"
        )
        connection.commit()


def _w3_clean(value: Any) -> str:
    if value is None:
        return ""
    return str(value).strip()


def _w3_key(value: Any) -> str:
    return _w3_clean(value).casefold()


def _w3_number(value: Any, default: float = 0.0) -> float:
    try:
        return float(value)
    except (TypeError, ValueError):
        return default


def _w3_remaining_grams(spool: dict[str, Any]) -> float:
    nominal = _w3_number(spool.get("label_weight"), 0.0)
    used = _w3_number(spool.get("weight_used"), 0.0)
    return max(nominal - used, 0.0)


def _w3_is_active_stock(spool: dict[str, Any]) -> bool:
    if spool.get("archived_at"):
        return False
    return _w3_remaining_grams(spool) > W3_EMPTY_EPSILON_G


def _w3_product_key(spool: dict[str, Any]) -> tuple[str, ...]:
    return (
        _w3_key(spool.get("brand")),
        _w3_key(spool.get("material")),
        _w3_key(spool.get("subtype")),
        _w3_key(spool.get("slicer_filament")),
        _w3_key(spool.get("rgba") or spool.get("color_name")),
    )


def _w3_spool_list(payload: Any) -> list[dict[str, Any]]:
    if isinstance(payload, list):
        return [item for item in payload if isinstance(item, dict)]

    if isinstance(payload, dict):
        for key in ("items", "spools", "results", "data"):
            value = payload.get(key)
            if isinstance(value, list):
                return [item for item in value if isinstance(item, dict)]

    return []


# P28J_BAMBUDDY_130_R1: fail closed on malformed inventory in ownership paths.
# Keep _w3_spool_list tolerant for non-destructive UI/catalog consumers.
def _w3_spool_list_safety(payload: Any) -> list[dict[str, Any]]:
    if isinstance(payload, list):
        rows = payload
    elif isinstance(payload, dict):
        if any(key in payload for key in ("error", "errors", "detail", "exception")):
            raise HTTPException(502, "Bambuddy a renvoye une erreur sous forme d'inventaire.")
        candidates = [payload[key] for key in ("items", "spools", "results", "data") if key in payload]
        if len(candidates) != 1 or not isinstance(candidates[0], list):
            raise HTTPException(502, "Inventaire Bambuddy de format inattendu. Operation NFC refusee.")
        rows = candidates[0]
    else:
        raise HTTPException(502, "Inventaire Bambuddy illisible. Operation NFC refusee.")
    ids: set[int] = set()
    for row in rows:
        if not isinstance(row, dict):
            raise HTTPException(502, "Inventaire Bambuddy malforme (ligne non objet).")
        value = row.get("id")
        if isinstance(value, bool):
            raise HTTPException(502, "Identifiant de bobine invalide dans Bambuddy.")
        try:
            spool_id = int(value)
        except (TypeError, ValueError, OverflowError):
            raise HTTPException(502, "Identifiant de bobine absent dans Bambuddy.")
        if spool_id <= 0 or spool_id in ids:
            raise HTTPException(502, "Inventaire Bambuddy incoherent : identifiant invalide ou double.")
        ids.add(spool_id)
    return rows


# WYLYN3D_SPOOL_IDENTIFY_V1
# Seuil au-delà duquel un poids mesuré nettement supérieur
# au poids restant stocké est interprété comme un refill
# probable plutôt qu'une simple mise à jour.
W3_IDENTIFY_REFILL_DELTA_G = 50.0
W3_WEIGHT_UPDATE_MIN_DELTA_G = 1.0

class SpoolIdentifyInput(BaseModel):
    left_uid: str | None = None
    right_uid: str | None = None

    weight_g: float = Field(
        ge=0,
        le=100000,
    )


@app.post("/api/spool/identify")
async def spool_identify(
    payload: SpoolIdentifyInput,
) -> dict[str, Any]:
    try:
        left_uid = normalize_uid(payload.left_uid) if payload.left_uid else None
        right_uid = normalize_uid(payload.right_uid) if payload.right_uid else None
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc

    if left_uid and right_uid and left_uid == right_uid:
        raise HTTPException(
            status_code=409,
            detail="Les deux côtés ne peuvent pas utiliser le même UID.",
        )

    aliases = {
        "left": resolve_uid(left_uid),
        "right": resolve_uid(right_uid),
    }
    external_aliases = {
        "left": resolve_external_uid(left_uid),
        "right": resolve_external_uid(right_uid),
    }

    regular_spool_ids = {
        int(alias["spool_id"])
        for alias in aliases.values()
        if alias is not None
    }
    external_spool_ids = {
        int(alias["spool_id"])
        for alias in external_aliases.values()
        if alias is not None
    }
    all_spool_ids = regular_spool_ids | external_spool_ids

    if len(all_spool_ids) > 1:
        raise HTTPException(
            status_code=409,
            detail=(
                "Les tags détectés sont associés à plusieurs bobines "
                f"Bambuddy différentes ({sorted(all_spool_ids)})."
            ),
        )

    if not all_spool_ids:
        return {
            "status": "unknown",
            "left_uid": left_uid,
            "right_uid": right_uid,
            "weight_g": payload.weight_g,
            "suggested_action": "create_new",
        }

    spool_id = next(iter(all_spool_ids))

    try:
        bambuddy_payload = await bambuddy_get(
            [
                "/api/v1/inventory/spools",
                "/api/v1/inventory/spools/",
            ]
        )
    except Exception as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc

    spools = _w3_spool_list(bambuddy_payload)
    current = next(
        (spool for spool in spools if int(spool.get("id") or 0) == spool_id),
        None,
    )

    if not current:
        released = _w3_release_orphan_aliases(spool_id)
        return {
            "status": "unknown",
            "left_uid": left_uid,
            "right_uid": right_uid,
            "weight_g": payload.weight_g,
            "suggested_action": "create_new",
            "orphan_released": True,
            "orphan_spool_id": spool_id,
            **released,
        }

    remaining_g = _w3_remaining_grams(current)
    core_weight_g = max(_w3_number(current.get("core_weight"), 0.0), 0.0)
    measured_remaining_g = max(payload.weight_g - core_weight_g, 0.0)

    external_read_only = bool(external_spool_ids) and not bool(regular_spool_ids)

    if external_read_only:
        ext = next(
            (item for item in external_aliases.values() if item is not None),
            None,
        ) or {}
        if core_weight_g <= 0:
            suggested_action = "external_core_weight_missing"
        elif measured_remaining_g > remaining_g + W3_IDENTIFY_REFILL_DELTA_G:
            suggested_action = "external_refill_review"
        else:
            suggested_action = "update_external_read_only"
        status = "external_known"
    else:
        ext = {}
        if core_weight_g <= 0:
            suggested_action = "core_weight_missing"
        elif measured_remaining_g > remaining_g + W3_IDENTIFY_REFILL_DELTA_G:
            suggested_action = "new_spool_probable_refill"
        else:
            suggested_action = "update"
        status = "known"

    return {
        "status": status,
        "spool_id": spool_id,
        "left_uid": left_uid,
        "right_uid": right_uid,
        "weight_g": payload.weight_g,
        "core_weight_g": core_weight_g,
        "measured_remaining_g": measured_remaining_g,
        "remaining_g": remaining_g,
        "is_active_stock": _w3_is_active_stock(current),
        "brand": current.get("brand"),
        "material": current.get("material"),
        "subtype": current.get("subtype"),
        "color_name": current.get("color_name"),
        "rgba": current.get("rgba"),
        "storage_location": current.get("storage_location"),
        "suggested_action": suggested_action,
        "external_read_only": external_read_only,
        "external_protocol": ext.get("protocol"),
    }


class SpoolUpdateWeightInput(BaseModel):
    spool_id: int = Field(gt=0)
    left_uid: str
    right_uid: str
    weight_g: float = Field(ge=0, le=100000)


@app.post("/api/spool/update-weight")
async def spool_update_weight(
    payload: SpoolUpdateWeightInput,
) -> dict[str, Any]:

    try:
        left_uid = normalize_uid(payload.left_uid)
        right_uid = normalize_uid(payload.right_uid)
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail=str(exc),
        ) from exc

    if left_uid == right_uid:
        raise HTTPException(
            status_code=409,
            detail="Les deux tags ne peuvent pas avoir le même UID.",
        )

    left_alias = resolve_uid(left_uid)
    right_alias = resolve_uid(right_uid)

    if not left_alias or not right_alias:
        raise HTTPException(
            status_code=409,
            detail="Les deux tags doivent déjà être associés.",
        )

    resolved_spool_ids = {
        int(left_alias["spool_id"]),
        int(right_alias["spool_id"]),
    }

    if resolved_spool_ids != {payload.spool_id}:
        raise HTTPException(
            status_code=409,
            detail=(
                "Les tags présents ne correspondent pas "
                f"à la bobine #{payload.spool_id}."
            ),
        )

    try:
        bambuddy_payload = await bambuddy_get(
            [
                "/api/v1/inventory/spools",
                "/api/v1/inventory/spools/",
            ]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=str(exc),
        ) from exc

    spools = _w3_spool_list(bambuddy_payload)

    current = next(
        (
            spool
            for spool in spools
            if int(spool.get("id", 0)) == payload.spool_id
        ),
        None,
    )

    if not current:
        raise HTTPException(
            status_code=404,
            detail=f"Bobine Bambuddy #{payload.spool_id} introuvable.",
        )

    label_weight_g = max(
        _w3_number(current.get("label_weight"), 0.0),
        0.0,
    )

    core_weight_g = max(
        _w3_number(current.get("core_weight"), 0.0),
        0.0,
    )

    if label_weight_g <= 0:
        raise HTTPException(
            status_code=409,
            detail="Poids nominal de la bobine absent ou invalide.",
        )

    if core_weight_g <= 0:
        raise HTTPException(
            status_code=409,
            detail="Poids du mandrin absent ou invalide.",
        )

    previous_remaining_g = _w3_remaining_grams(current)

    measured_remaining_g = max(
        payload.weight_g - core_weight_g,
        0.0,
    )

    measured_remaining_g = min(
        measured_remaining_g,
        label_weight_g,
    )
    weight_delta_g = abs(
        measured_remaining_g
        - previous_remaining_g
    )

    if weight_delta_g < W3_WEIGHT_UPDATE_MIN_DELTA_G:
        return {
            "status": "unchanged",
            "spool_id": payload.spool_id,
            "weight_g": payload.weight_g,
            "core_weight_g": core_weight_g,
            "label_weight_g": label_weight_g,
            "previous_remaining_g": previous_remaining_g,
            "measured_remaining_g": measured_remaining_g,
            "weight_delta_g": weight_delta_g,
        }

    if (
        measured_remaining_g
        > previous_remaining_g + W3_IDENTIFY_REFILL_DELTA_G
    ):
        raise HTTPException(
            status_code=409,
            detail={
                "status": "new_spool_probable_refill",
                "spool_id": payload.spool_id,
                "previous_remaining_g": previous_remaining_g,
                "measured_remaining_g": measured_remaining_g,
            },
        )

    weight_used_g = max(
        label_weight_g - measured_remaining_g,
        0.0,
    )

    try:
        await bambuddy_request(
            "PATCH",
            f"/api/v1/inventory/spools/{payload.spool_id}",
            {
                "weight_used": round(weight_used_g, 2),
                "data_origin": "wylyn3d-station",
            },
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=str(exc),
        ) from exc

    return {
        "status": "updated",
        "spool_id": payload.spool_id,
        "weight_g": payload.weight_g,
        "core_weight_g": core_weight_g,
        "label_weight_g": label_weight_g,
        "previous_remaining_g": previous_remaining_g,
        "measured_remaining_g": measured_remaining_g,
        "weight_used_g": weight_used_g,
    }

async def _w3_update_external_read_only_weight(
    spool_id: int,
    gross_weight_g: float,
) -> dict[str, Any]:
    try:
        bambuddy_payload = await bambuddy_get(
            [
                "/api/v1/inventory/spools",
                "/api/v1/inventory/spools/",
            ]
        )
    except Exception as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc

    spools = _w3_spool_list(bambuddy_payload)
    current = next(
        (spool for spool in spools if int(spool.get("id") or 0) == int(spool_id)),
        None,
    )
    if not current:
        released = _w3_release_orphan_aliases(spool_id)
        raise HTTPException(
            status_code=409,
            detail={
                "status": "external_orphan_released",
                "spool_id": spool_id,
                **released,
            },
        )

    label_weight_g = max(_w3_number(current.get("label_weight"), 0.0), 0.0)
    core_weight_g = max(_w3_number(current.get("core_weight"), 0.0), 0.0)
    if label_weight_g <= 0 or core_weight_g <= 0:
        raise HTTPException(
            status_code=409,
            detail="Poids nominal ou poids du mandrin absent pour le tag externe.",
        )

    previous_remaining_g = _w3_remaining_grams(current)
    measured_remaining_g = min(
        max(float(gross_weight_g) - core_weight_g, 0.0),
        label_weight_g,
    )
    delta = abs(measured_remaining_g - previous_remaining_g)

    if measured_remaining_g > previous_remaining_g + W3_IDENTIFY_REFILL_DELTA_G:
        return {
            "status": "external_refill_review",
            "spool_id": spool_id,
            "previous_remaining_g": previous_remaining_g,
            "measured_remaining_g": measured_remaining_g,
            "core_weight_g": core_weight_g,
            "label_weight_g": label_weight_g,
        }

    if delta < W3_WEIGHT_UPDATE_MIN_DELTA_G:
        return {
            "status": "unchanged",
            "spool_id": spool_id,
            "previous_remaining_g": previous_remaining_g,
            "measured_remaining_g": measured_remaining_g,
            "weight_delta_g": delta,
            "core_weight_g": core_weight_g,
            "label_weight_g": label_weight_g,
        }

    weight_used_g = max(label_weight_g - measured_remaining_g, 0.0)
    try:
        await bambuddy_request(
            "PATCH",
            f"/api/v1/inventory/spools/{spool_id}",
            {
                "weight_used": round(weight_used_g, 2),
                "last_scale_weight": int(round(gross_weight_g)),
                "last_weighed_at": utc_now(),
                "data_origin": "wylyn3d-station-external-read-only",
            },
        )
    except Exception as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc

    return {
        "status": "updated",
        "spool_id": spool_id,
        "gross_weight_g": gross_weight_g,
        "core_weight_g": core_weight_g,
        "label_weight_g": label_weight_g,
        "previous_remaining_g": previous_remaining_g,
        "measured_remaining_g": measured_remaining_g,
        "weight_used_g": weight_used_g,
    }


class SpoolProcessWeighInput(BaseModel):
    # V1.8.42: les formats externes peuvent n'avoir qu'un seul tag physique.
    # Le flux Wylyn3D historique continue, lui, a exiger les deux UID.
    left_uid: str | None = None
    right_uid: str | None = None
    weight_g: float = Field(ge=0, le=100000)


@app.post("/api/spool/process-weigh")
async def spool_process_weigh(
    payload: SpoolProcessWeighInput,
) -> dict[str, Any]:
    """
    Traite une pesée complète initiée par la station.

    - identifie les deux tags ;
    - ne modifie rien si la bobine est inconnue ;
    - ne modifie rien si un refill est probable ;
    - valide la cohérence de la pesée ;
    - laisse le flux natif Station gérer Bambuddy et le poids NFC.
    """

    if not payload.left_uid and not payload.right_uid:
        raise HTTPException(
            status_code=400,
            detail="Au moins un UID NFC est requis.",
        )

    identification = await spool_identify(
        SpoolIdentifyInput(
            left_uid=payload.left_uid,
            right_uid=payload.right_uid,
            weight_g=payload.weight_g,
        )
    )

    suggested_action = str(
        identification.get("suggested_action")
        or ""
    )

    # Tag externe connu : mise a jour Bambuddy uniquement. Le support RFID
    # d'origine reste strictement en lecture seule et aucun write_tag n'est arme.
    if (
        identification.get("status") == "external_known"
        and suggested_action == "update_external_read_only"
    ):
        spool_id = int(identification["spool_id"])
        weight_update = await _w3_update_external_read_only_weight(
            spool_id,
            payload.weight_g,
        )
        if weight_update.get("status") == "external_refill_review":
            return {
                **identification,
                "processed": False,
                "suggested_action": "external_refill_review",
                "weight_update": weight_update,
                "nfc_queued": False,
            }
        return {
            **identification,
            "processed": True,
            "suggested_action": (
                "external_unchanged"
                if weight_update.get("status") == "unchanged"
                else "external_updated"
            ),
            "remaining_g": weight_update.get("measured_remaining_g"),
            "weight_update": weight_update,
            "nfc_queued": False,
            "external_read_only": True,
        }

    # Inconnu, refill probable, mandrin inconnu, etc.
    # Aucun effet de bord dans ces cas.
    if (
        identification.get("status") != "known"
        or suggested_action != "update"
    ):
        return {
            **identification,
            "processed": False,
            "nfc_queued": False,
        }

    spool_id = int(identification["spool_id"])

    # Un seul tag Wylyn3D ne suffit jamais pour une mise a jour classique :
    # on attend la paire afin de conserver la securite gauche/droite historique.
    if not payload.left_uid or not payload.right_uid:
        return {
            **identification,
            "processed": False,
            "suggested_action": "pair_required",
            "nfc_queued": False,
        }

    # Ne pas modifier Bambuddy si une autre écriture
    # NFC est déjà en cours.
    pending_write = _w3_pending_write_payload_dict()

    if pending_write is not None:
        raise HTTPException(
            status_code=409,
            detail=(
                "Une écriture NFC est déjà en cours "
                f"pour la bobine "
                f"#{pending_write.get('spool_id')}."
            ),
        )

    # WYLYN3D_NATIVE_WEIGHT_FLOW_V1
    #
    # Pour une bobine Wylyn3D deja connue, cet endpoint
    # ne fait plus que l'identification / preflight.
    #
    # La mise a jour autoritaire du poids est assuree
    # ensuite par /api/station/nfc/weight depuis la Station.
    # Ce flux gere :
    # - Bambuddy
    # - revision W3W1
    # - patch NDEF minimal
    # - verification LEFT / RIGHT
    #
    # Surtout : ne jamais armer ici un write-tag statique.
    return {
        **identification,
        "processed": False,
        "suggested_action": "update",
        "remaining_g": identification.get(
            "measured_remaining_g"
        ),
        "weight_update": None,
        "nfc_queued": False,
        "nfc_write": None,
        "weight_transport": "native_station_weight",
    }


# WYLYN3D_FILAMENT_PRESET_LINK_V1

def ensure_w3_filament_presets_table() -> None:
    with connect_db() as connection:
        connection.executescript(
            """
            CREATE TABLE IF NOT EXISTS w3_filament_presets (
                product_key TEXT PRIMARY KEY,
                cloud_setting_id TEXT NOT NULL,
                preset_name TEXT,
                created_at TEXT NOT NULL,
                updated_at TEXT NOT NULL
            );
            """
        )
        connection.commit()


def _w3_product_key_str(spool: dict[str, Any]) -> str:
    return "|".join(_w3_product_key(spool))


@app.get("/api/cloud/filaments")
async def w3_cloud_filaments_proxy() -> Any:
    """
    Proxy simple vers Bambuddy pour lister les presets filament
    cloud disponibles (utilisé par l'écran de liaison sur la balance).
    """
    try:
        return await bambuddy_get(["/api/v1/cloud/filaments"])
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=str(exc),
        ) from exc


class LinkFilamentPresetInput(BaseModel):
    spool_id: int = Field(gt=0)
    cloud_setting_id: str = Field(min_length=1)
    preset_name: str | None = None


@app.post("/api/spool/link-filament-preset")
async def spool_link_filament_preset(
    payload: LinkFilamentPresetInput,
) -> dict[str, Any]:
    """
    Associe le produit filament (brand+material+subtype+couleur) d'une
    bobine à un preset Bambu Studio cloud (setting_id). Cette association
    est ensuite réutilisée automatiquement pour toute bobine du même
    produit lors de la configuration d'un slot AMS.
    """
    ensure_w3_filament_presets_table()

    try:
        bambuddy_payload = await bambuddy_get(
            [
                "/api/v1/inventory/spools",
                "/api/v1/inventory/spools/",
            ]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=str(exc),
        ) from exc

    spools = _w3_spool_list(bambuddy_payload)

    current = next(
        (
            spool
            for spool in spools
            if int(spool.get("id") or 0) == payload.spool_id
        ),
        None,
    )

    if not current:
        raise HTTPException(
            status_code=404,
            detail=(
                f"Bobine Bambuddy #{payload.spool_id} introuvable."
            ),
        )

    product_key = _w3_product_key_str(current)
    now = utc_now()

    with connect_db() as connection:
        connection.execute(
            """
            INSERT INTO w3_filament_presets (
                product_key,
                cloud_setting_id,
                preset_name,
                created_at,
                updated_at
            )
            VALUES (?, ?, ?, ?, ?)
            ON CONFLICT(product_key) DO UPDATE SET
                cloud_setting_id = excluded.cloud_setting_id,
                preset_name = excluded.preset_name,
                updated_at = excluded.updated_at
            """,
            (
                product_key,
                payload.cloud_setting_id,
                payload.preset_name,
                now,
                now,
            ),
        )
        connection.commit()

    return {
        "product_key": product_key,
        "spool_id": payload.spool_id,
        "cloud_setting_id": payload.cloud_setting_id,
        "preset_name": payload.preset_name,
    }


# WYLYN3D_SPOOL_ASSIGN_LOCATION_V1

from urllib.parse import urlencode


class AssignLocationInput(BaseModel):
    spool_id: int = Field(gt=0)
    location_type: str
    storage_location_label: str | None = None
    ams_id: int | None = None
    tray_id: int | None = None
    tray_uuid: str | None = None
    force: bool = False


async def _w3_get_spool(spool_id: int) -> dict[str, Any]:
    try:
        spool = await bambuddy_get(
            [f"/api/v1/inventory/spools/{spool_id}"]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=str(exc),
        ) from exc

    if not isinstance(spool, dict):
        raise HTTPException(
            status_code=404,
            detail=f"Bobine Bambuddy #{spool_id} introuvable.",
        )

    return spool


# W3_P23B_R2_AMS_PHYSICAL_20261025
# A dedicated read of the *physical* AMS status, not the Bambuddy spool registry.
# Unlike /api/mobile/printer/ams-slots (printing), this view includes empty trays.
async def _w3_p23b_r2_ams_physical(printer_id: int):
    if int(printer_id) != PRINTER_ID:
        raise HTTPException(status_code=409, detail='Imprimante différente de la cible du Bridge.')
    try:
        raw = await bambuddy_get([f'/api/v1/printers/{printer_id}/status'])
    except Exception as exc:
        raise HTTPException(status_code=502, detail=f'Lecture AMS indisponible : {exc}') from exc
    state = raw.get('data', raw) if isinstance(raw, dict) else None
    if not isinstance(state, dict):
        raise HTTPException(status_code=502, detail='État de l’imprimante incorrect.')
    connected = state.get('connected') is True
    units = state.get('ams')
    if not isinstance(units, list):
        units = []
    result = []
    seen_units = set()
    for unit in units:
        if not isinstance(unit, dict):
            continue
        unit_raw = unit.get('id')
        # Bambuddy variants return numeric IDs as integers or decimal strings.
        if type(unit_raw) is int:
            unit_id = unit_raw
        elif isinstance(unit_raw, str) and unit_raw.isdecimal():
            unit_id = int(unit_raw)
        else:
            continue
        if not 0 <= unit_id < 16 or unit_id in seen_units:
            continue
        seen_units.add(unit_id)
        trays = unit.get('tray')
        if not isinstance(trays, list):
            trays = []
        indexed = {}
        for t in trays:
            if not isinstance(t, dict):
                continue
            tid_raw=t.get('id')
            if type(tid_raw) is int:
                tid=tid_raw
            elif isinstance(tid_raw, str) and tid_raw.isdecimal():
                tid=int(tid_raw)
            else:
                continue
            if not 0 <= tid <= 3:
                continue
            if tid in indexed:
                indexed[tid] = None  # Duplicate => status unknown, fail closed.
            else:
                indexed[tid] = t
        for tid in range(4):
            tray = indexed.get(tid)
            raw_exists = tray.get('exists') if isinstance(tray, dict) else None
            known = type(raw_exists) is bool or (type(raw_exists) is int and raw_exists in (0,1))
            if not connected or not known:
                status = 'unknown'
            elif bool(raw_exists):
                status = 'occupied'
            else:
                status = 'free'
            result.append({'ams_id':unit_id,'tray_id':tid,'display_number': unit_id*4+tid+1,
                           'status': status, 'selectable':status=='free'})
    return {'printer_id':printer_id, 'connected':connected, 'slots':result,
            'source':'printer-status-tray-exists', 'live':True}


@app.get('/api/web/printer/ams-destination-slots')
async def _w3_p23b_r2_ams_destination_slots(printer_id: int = PRINTER_ID):
    response = await _w3_p23b_r2_ams_physical(printer_id)
    response['count'] = len(response['slots'])
    return response


@app.post("/api/spool/assign-location")
async def spool_assign_location(
    payload: AssignLocationInput,
) -> dict[str, Any]:
    if payload.location_type not in ("external", "stock", "ams"):
        raise HTTPException(
            status_code=422,
            detail=(
                "location_type doit être 'external', "
                "'stock' ou 'ams'."
            ),
        )

    spool = await _w3_get_spool(payload.spool_id)

    if payload.location_type in ("external", "stock"):
        label = (
            payload.storage_location_label
            or (
                "Porte-bobine extérieur"
                if payload.location_type == "external"
                else "Stock"
            )
        )

        try:
            await bambuddy_request(
                "PATCH",
                f"/api/v1/inventory/spools/{payload.spool_id}",
                {"storage_location": label},
            )
        except Exception as exc:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Échec de la mise à jour de "
                    f"l'emplacement : {exc}"
                ),
            ) from exc

        return {
            "spool_id": payload.spool_id,
            "location_type": payload.location_type,
            "storage_location": label,
        }

    if payload.ams_id is None or payload.tray_id is None:
        raise HTTPException(
            status_code=422,
            detail=(
                "ams_id et tray_id sont requis pour "
                "location_type='ams'."
            ),
        )

    # W3_P23B_R2_AMS_PHYSICAL_20261025 : fail closed, regardless of stale UI.
    # force=True is also refused: no silent overwrite of a physically occupied tray.
    if payload.force:
        raise HTTPException(409, 'Forçage AMS refusé : libérer physiquement le slot.')
    availability = await _w3_p23b_r2_ams_physical(PRINTER_ID)
    matches = [x for x in availability['slots']
               if x['ams_id'] == payload.ams_id and x['tray_id'] == payload.tray_id]
    if len(matches) != 1 or matches[0]['status'] != 'free':
        state = matches[0]['status'] if len(matches)==1 else 'non identifié'
        raise HTTPException(409, f'Slot AMS {payload.ams_id}/{payload.tray_id} non libre ({state}).')

    product_key = _w3_product_key_str(spool)

    ensure_w3_filament_presets_table()

    with connect_db() as connection:
        preset_row = connection.execute(
            """
            SELECT cloud_setting_id
            FROM w3_filament_presets
            WHERE product_key = ?
            """,
            (product_key,),
        ).fetchone()

    if not preset_row:
        return {
            "spool_id": payload.spool_id,
            "location_type": "ams",
            "preset_needed": True,
            "product_key": product_key,
        }

    setting_id = preset_row["cloud_setting_id"]

    try:
        setting = await bambuddy_get(
            [f"/api/v1/cloud/settings/{setting_id}"]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=(
                "Impossible de récupérer le preset "
                f"cloud {setting_id} : {exc}"
            ),
        ) from exc

    if not isinstance(setting, dict):
        raise HTTPException(
            status_code=502,
            detail="Réponse de preset cloud inattendue.",
        )

    setting_detail = setting.get("setting", {})

    try:
        nozzle_temp_min = int(
            float(
                setting_detail.get(
                    "nozzle_temperature_range_low", 190
                )
            )
        )
        nozzle_temp_max = int(
            float(
                setting_detail.get(
                    "nozzle_temperature_range_high", 220
                )
            )
        )
    except (TypeError, ValueError):
        nozzle_temp_min = 190
        nozzle_temp_max = 220

    tray_info_idx = setting.get("base_id") or "GFA00"
    tray_type = _w3_clean(spool.get("material")) or "PLA"
    tray_sub_brands = _w3_clean(spool.get("subtype")) or tray_type
    tray_color = _w3_clean(spool.get("rgba")) or "FFFFFFFF"

    configure_path = (
        f"/api/v1/printers/{PRINTER_ID}/slots/"
        f"{payload.ams_id}/{payload.tray_id}/configure"
    )

    query = urlencode(
        {
            "tray_info_idx": tray_info_idx,
            "tray_type": tray_type,
            "tray_sub_brands": tray_sub_brands,
            "tray_color": tray_color,
            "nozzle_temp_min": nozzle_temp_min,
            "nozzle_temp_max": nozzle_temp_max,
        }
    )

    try:
        await bambuddy_request(
            "POST",
            f"{configure_path}?{query}",
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=(
                "Échec de la configuration du slot AMS : "
                f"{exc}"
            ),
        ) from exc

    _w3_arm_ams_config(
        spool_id=payload.spool_id,
        ams_id=payload.ams_id,
        tray_id=payload.tray_id,
        tray_info_idx=tray_info_idx,
        tray_type=tray_type,
        tray_sub_brands=tray_sub_brands,
        tray_color=tray_color,
        nozzle_temp_min=nozzle_temp_min,
        nozzle_temp_max=nozzle_temp_max,
    )

    try:
        await bambuddy_request(
            "PATCH",
            f"/api/v1/inventory/spools/{payload.spool_id}",
            {
                "storage_location": (
                    f"AMS - slot {payload.ams_id}/"
                    f"{payload.tray_id}"
                )
            },
        )
    except Exception:
        pass

    tray_uuid_clean = (payload.tray_uuid or "").strip()
    tray_uuid_linked = False
    tray_uuid_error = None

    if tray_uuid_clean:
        try:
            await bambuddy_request(
                "PATCH",
                f"/api/v1/inventory/spools/{payload.spool_id}/link-tag",
                {
                    "tray_uuid": tray_uuid_clean,
                    "data_origin": "wylyn3d_station",
                },
            )
            tray_uuid_linked = True
        except Exception as exc:
            tray_uuid_error = str(exc)

    return {
        "spool_id": payload.spool_id,
        "location_type": "ams",
        "ams_id": payload.ams_id,
        "tray_id": payload.tray_id,
        "tray_uuid": tray_uuid_clean or None,
        "tray_uuid_linked": tray_uuid_linked,
        "tray_uuid_error": tray_uuid_error,
        "tray_info_idx": tray_info_idx,
        "tray_type": tray_type,
        "tray_color": tray_color,
        "nozzle_temp_min": nozzle_temp_min,
        "nozzle_temp_max": nozzle_temp_max,
    }



# WYLYN3D_EXISTING_SPOOLS_V1
#
# Liste compacte des bobines Bambuddy utilisable par l'ecran de la Station
# pour attribuer des tags NFC a une bobine DEJA EXISTANTE.
#
# Lecture seule :
# - aucune creation de bobine ;
# - aucune modification Bambuddy ;
# - aucune association NFC.


@app.get("/api/station/spools")
async def station_existing_spools(
    include_inactive: bool = False,
) -> dict[str, Any]:

    try:
        bambuddy_payload = await bambuddy_get(
            [
                "/api/v1/inventory/spools",
                "/api/v1/inventory/spools/",
            ]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=f"Inventaire Bambuddy indisponible : {exc}",
        ) from exc

    raw_spools = _w3_spool_list(bambuddy_payload)

    with connect_db() as connection:
        alias_rows = connection.execute(
            """
            SELECT uid, spool_id, side, created_at
            FROM tag_aliases
            ORDER BY spool_id, side, created_at
            """
        ).fetchall()

    aliases_by_spool: dict[int, list[dict[str, Any]]] = {}

    for row in alias_rows:
        spool_id = int(row["spool_id"])

        aliases_by_spool.setdefault(
            spool_id,
            [],
        ).append(
            {
                "uid": str(row["uid"]),
                "side": str(row["side"]),
                "created_at": row["created_at"],
            }
        )

    result: list[dict[str, Any]] = []

    for spool in raw_spools:
        if not isinstance(spool, dict):
            continue

        try:
            spool_id = int(spool.get("id"))
        except (TypeError, ValueError):
            continue

        active = _w3_is_active_stock(spool)

        if not include_inactive and not active:
            continue

        filament = spool.get("filament")
        if not isinstance(filament, dict):
            filament = {}

        brand = (
            spool.get("brand")
            or filament.get("brand")
            or ""
        )

        material = (
            spool.get("material")
            or filament.get("material")
            or ""
        )

        subtype = (
            spool.get("subtype")
            or filament.get("subtype")
            or filament.get("name")
            or ""
        )

        color_name = (
            spool.get("color_name")
            or filament.get("color_name")
            or ""
        )

        color_hex = (
            spool.get("rgba")
            or spool.get("color_hex")
            or filament.get("rgba")
            or filament.get("color_hex")
            or ""
        )

        remaining_g = _w3_remaining_grams(spool)

        tags = aliases_by_spool.get(
            spool_id,
            [],
        )

        label_parts = [f"#{spool_id}"]

        for value in (
            brand,
            material,
            subtype,
            color_name,
        ):
            text_value = str(value).strip()
            if text_value and text_value not in label_parts:
                label_parts.append(text_value)

        result.append(
            {
                "spool_id": spool_id,
                "label": " - ".join(label_parts),
                "brand": str(brand).strip() or None,
                "material": str(material).strip() or None,
                "subtype": str(subtype).strip() or None,
                "color_name": str(color_name).strip() or None,
                "color_hex": str(color_hex).strip() or None,
                "remaining_g": (
                    float(remaining_g)
                    if remaining_g is not None
                    else None
                ),
                "active": bool(active),
                "has_tags": bool(tags),
                "tags": tags,
            }
        )

    result.sort(
        key=lambda item: int(item["spool_id"]),
        reverse=True,
    )

    return {
        "count": len(result),
        "include_inactive": include_inactive,
        "spools": result,
    }


# WYLYN3D_SPOOL_QUEUE_NFC_WRITE_V1


# WYLYN3D_SINGLE_OR_DUAL_NFC_V1
class QueueNfcWriteInput(BaseModel):
    spool_id: int = Field(gt=0)

    # 2 conserve exactement le comportement historique.
    # 1 autorise un seul tag physique sur LEFT ou RIGHT.
    tag_count: int = Field(default=2, ge=1, le=2)


@app.post("/api/spool/queue-nfc-write")

async def spool_queue_nfc_write(
    payload: QueueNfcWriteInput,
) -> dict[str, Any]:
    """
    Arme une ecriture NFC pour une bobine Bambuddy existante.

    tag_count=2 : comportement historique dual.
    tag_count=1 : un seul lecteur/tag suffit.

    Cette route ne cree, ne supprime et n'archive jamais la
    bobine cible ou l'ancien proprietaire d'un tag.
    """
    pending_write = _w3_pending_write_payload_dict()

    if pending_write is not None:
        raise HTTPException(
            status_code=409,
            detail=(
                "Un encodage NFC est déjà en cours "
                f"pour la bobine "
                f"#{pending_write.get('spool_id')}."
            ),
        )

    spool_id = int(payload.spool_id)
    tag_count = int(payload.tag_count)
    p21d_state = _w3_p21d_status(spool_id)
    if p21d_state == 'prepared':
        raise HTTPException(409, 'Bobine preparee : pesee U177 obligatoire avant NFC.')
    if p21d_state == 'encoded':
        raise HTTPException(409, 'Bobine deja encodee : doublon interdit.')
    if p21d_state == 'weighed' and tag_count != 2:
        raise HTTPException(409, 'Bobine preparee : deux tags requis.')

    _w3_ensure_dual_table()

    # Nouvelle session totalement propre.
    with connect_db() as connection:
        connection.execute(
            """
            DELETE FROM dual_tag_write_sessions
            WHERE spool_id = ?
            """,
            (spool_id,),
        )
        connection.commit()

    _w3_dual_session(spool_id)

    # Attribution a une bobine EXISTANTE :
    # on peut detacher/reutiliser un tag, mais jamais finaliser
    # automatiquement son ancienne bobine.
    with connect_db() as connection:
        connection.execute(
            """
            UPDATE dual_tag_write_sessions
            SET
                required_tags = ?,
                primary_side = NULL,
                finalize_recycled = 0,
                updated_at = ?
            WHERE spool_id = ?
            """,
            (
                tag_count,
                utc_now(),
                spool_id,
            ),
        )
        connection.commit()

    try:
        queued = await bambuddy_request(
            "POST",
            "/api/v1/spoolbuddy/nfc/write-tag",
            {
                "device_id": SPOOLBUDDY_DEVICE_ID,
                "spool_id": spool_id,
            },
        )

        nfc_write = (
            queued
            if isinstance(queued, dict)
            else {"status": "queued"}
        )

        # WYLYN3D_QUEUE_NFC_PENDING_CONFIRM_V1
        #
        # Bambuddy peut accepter write-tag avant que son
        # heartbeat n'expose pending_write_payload dans
        # native_status.
        #
        # Ne jamais annoncer la session comme prete au HMI
        # avant que le pending distant corresponde reellement
        # a la bobine demandee.
        pending_confirmed = None

        for _ in range(100):
            candidate = _w3_pending_write_payload_dict()

            if candidate is not None:
                try:
                    candidate_spool = int(
                        candidate.get("spool_id") or 0
                    )
                except (TypeError, ValueError):
                    candidate_spool = 0

                if candidate_spool == spool_id:
                    pending_confirmed = candidate
                    break

                raise RuntimeError(
                    "Une autre commande NFC Bambuddy "
                    f"est devenue active "
                    f"(bobine #{candidate_spool})."
                )

            await asyncio.sleep(0.1)

        if pending_confirmed is None:
            raise RuntimeError(
                "Bambuddy a accepte l'encodage NFC de la "
                f"bobine #{spool_id}, mais la commande "
                "n'est pas devenue active dans les "
                "10 secondes."
            )

    except Exception as exc:
        with contextlib.suppress(Exception):
            await bambuddy_request(
                "POST",
                (
                    "/api/v1/spoolbuddy/devices/"
                    f"{SPOOLBUDDY_DEVICE_ID}/cancel-write"
                ),
            )

        with contextlib.suppress(Exception):
            with connect_db() as connection:
                connection.execute(
                    """
                    DELETE FROM dual_tag_write_sessions
                    WHERE spool_id = ?
                    """,
                    (spool_id,),
                )
                connection.commit()

        raise HTTPException(
            status_code=502,
            detail=(
                "L'encodage NFC n'a pas pu être armé : "
                f"{exc}"
            ),
        ) from exc

    session = _w3_dual_session(spool_id)

    return {
        "spool_id": spool_id,
        "tag_count": tag_count,
        "nfc_write": nfc_write,
        "session": session,
    }




# WYLYN3D_CANCEL_EXISTING_NFC_WRITE_V1

class CancelNfcWriteInput(BaseModel):
    spool_id: int = Field(gt=0)


@app.post("/api/spool/cancel-nfc-write")
# WYLYN3D_CANCEL_EXISTING_NFC_WRITE_V2
async def spool_cancel_nfc_write(
    payload: CancelNfcWriteInput,
) -> dict[str, Any]:
    """
    Annule un encodage NFC arme pour une bobine EXISTANTE.

    Important :
    la commande Bambuddy peut etre acceptee avant d'apparaitre
    dans _w3_pending_write_payload_dict().

    Une session locale non terminee est donc egalement une preuve
    qu'un cancel-write Bambuddy doit etre tente.

    Aucun etat local n'est detruit tant que cette annulation
    distante n'a pas reussi.
    """

    pending = _w3_pending_write_payload_dict()

    if pending is not None:
        try:
            expected_spool_id = int(
                pending["spool_id"]
            )
        except (
            KeyError,
            TypeError,
            ValueError,
        ) as exc:
            raise HTTPException(
                status_code=409,
                detail=(
                    "Commande write_tag Bambuddy invalide."
                ),
            ) from exc

        if expected_spool_id != payload.spool_id:
            raise HTTPException(
                status_code=409,
                detail=(
                    "Encodage actif pour la bobine "
                    f"#{expected_spool_id}, "
                    f"pas #{payload.spool_id}."
                ),
            )

    local_session_exists = False
    local_session_completed = False

    with connect_db() as connection:
        tables = {
            str(row["name"])
            for row in connection.execute(
                """
                SELECT name
                FROM sqlite_master
                WHERE type = 'table'
                """
            ).fetchall()
        }

        if "dual_tag_write_sessions" in tables:
            row = connection.execute(
                """
                SELECT
                    left_verified,
                    right_verified,
                    completed
                FROM dual_tag_write_sessions
                WHERE spool_id = ?
                """,
                (payload.spool_id,),
            ).fetchone()

            if row is not None:
                local_session_exists = True
                local_session_completed = (
                    int(row["completed"]) != 0
                )

                if (
                    int(row["left_verified"]) != 0
                    or int(row["right_verified"]) != 0
                ):
                    raise HTTPException(
                        status_code=409,
                        detail=(
                            "Une ecriture NFC physique "
                            "a deja ete verifiee. "
                            "La session doit etre reprise, "
                            "pas annulee."
                        ),
                    )

        if "w3_nfc_1831_tx" in tables:
            issued = connection.execute(
                """
                SELECT COUNT(*) AS n
                FROM w3_nfc_1831_tx
                WHERE spool_id = ?
                  AND state = 'prepared'
                  AND COALESCE(image, '') <> ''
                """,
                (payload.spool_id,),
            ).fetchone()

            if (
                issued is not None
                and int(issued["n"]) > 0
            ):
                raise HTTPException(
                    status_code=409,
                    detail=(
                        "Un job d'ecriture NFC "
                        "a deja ete emis. "
                        "La session est conservee "
                        "pour reprise."
                    ),
                )

    # Une session terminee n'est plus une demande
    # d'annulation active.
    local_active = (
        local_session_exists
        and not local_session_completed
    )

    must_cancel_bambuddy = (
        pending is not None
        or local_active
    )

    bambuddy_cancelled = False

    if must_cancel_bambuddy:
        try:
            cancel_result = await bambuddy_request(
                "POST",
                (
                    "/api/v1/spoolbuddy/devices/"
                    f"{SPOOLBUDDY_DEVICE_ID}/cancel-write"
                ),
            )

            bambuddy_cancelled = True

            print(
                "[W3 NFC] cancel-write Bambuddy OK "
                f"spool={payload.spool_id} "
                f"pending_visible="
                f"{pending is not None} "
                f"local_active={local_active} "
                f"result={cancel_result}"
            )

        except Exception as exc:
            # CRITIQUE :
            # ne surtout pas effacer la session locale.
            print(
                "[W3 NFC] cancel-write Bambuddy ECHEC "
                f"spool={payload.spool_id} "
                f"pending_visible="
                f"{pending is not None} "
                f"local_active={local_active} "
                f"error={exc}"
            )

            raise HTTPException(
                status_code=502,
                detail=(
                    "Impossible d'annuler le "
                    "write_tag Bambuddy. "
                    "La session locale a ete conservee : "
                    f"{exc}"
                ),
            ) from exc

    # Seulement APRES confirmation Bambuddy,
    # ou s'il n'existait reellement aucune session active.
    with connect_db() as connection:
        tables = {
            str(row["name"])
            for row in connection.execute(
                """
                SELECT name
                FROM sqlite_master
                WHERE type = 'table'
                """
            ).fetchall()
        }

        if "dual_tag_write_sessions" in tables:
            connection.execute(
                """
                DELETE FROM dual_tag_write_sessions
                WHERE spool_id = ?
                """,
                (payload.spool_id,),
            )

        if "w3_nfc_1831_plans" in tables:
            connection.execute(
                """
                DELETE FROM w3_nfc_1831_plans
                WHERE spool_id = ?
                """,
                (payload.spool_id,),
            )

        if "w3_nfc_1831_tx" in tables:
            connection.execute(
                """
                DELETE FROM w3_nfc_1831_tx
                WHERE spool_id = ?
                  AND state = 'prepared'
                """,
                (payload.spool_id,),
            )

        connection.commit()

    native_status["pending_command"] = None
    native_status["pending_write_payload"] = None

    return {
        "status": "cancelled",
        "spool_id": payload.spool_id,
        "bambuddy_cancelled":
            bambuddy_cancelled,
        "pending_was_visible":
            pending is not None,
        "local_session_was_active":
            local_active,
    }



# WYLYN3D_SLICE_BATCH_TRACKING_V1



def ensure_w3_slice_batches_tables() -> None:

    with connect_db() as connection:

        connection.executescript(

            """

            CREATE TABLE IF NOT EXISTS w3_slice_batches (

                id INTEGER PRIMARY KEY AUTOINCREMENT,

                library_file_id INTEGER NOT NULL,

                job_id INTEGER,

                pipeline_id INTEGER,

                pipeline_name TEXT,

                target_printer_id INTEGER,

                plate_ids TEXT NOT NULL,

                filament_presets TEXT,

                ams_mapping TEXT,

                source_context TEXT,

                created_at TEXT NOT NULL

            );



            CREATE TABLE IF NOT EXISTS w3_slice_batch_plates (

                batch_id INTEGER NOT NULL,

                plate_id INTEGER NOT NULL,

                queue_item_id INTEGER,

                printed_at TEXT,

                status TEXT NOT NULL DEFAULT 'available',

                PRIMARY KEY (batch_id, plate_id)

            );

            """

        )

        connection.commit()





class SliceBatchCreateInput(BaseModel):

    library_file_id: int = Field(gt=0)

    job_id: int | None = None

    pipeline_id: int | None = None

    pipeline_name: str | None = None

    target_printer_id: int | None = None

    plate_ids: list[int] = Field(default_factory=list)

    filament_presets: Any = None

    ams_mapping: list[int] = Field(min_length=1)

    source_context: Any = None





# WYLYN3D_SLICE_BATCH_AUTODETECT_V1

def _w3_unwrap_data(value: Any) -> Any:
    if (
        isinstance(value, dict)
        and isinstance(value.get("data"), (dict, list))
    ):
        return value["data"]
    return value


async def _w3_plate_usage_grams(
    library_file_id: int,
    plate_id: int,
) -> float:
    try:
        requirements_raw = await bambuddy_get(
            [
                "/api/v1/library/files/"
                f"{library_file_id}/filament-requirements"
                f"?plate_id={plate_id}"
            ]
        )
    except Exception:
        return 0.0

    requirements = _w3_unwrap_data(requirements_raw)

    if not isinstance(requirements, dict):
        return 0.0

    filaments = requirements.get("filaments")

    if not isinstance(filaments, list):
        return 0.0

    total = 0.0
    any_used_in_plate = False

    for filament in filaments:
        if not isinstance(filament, dict):
            continue

        if filament.get("used_in_plate") is True:
            any_used_in_plate = True

        value = (
            filament.get("used_grams")
            if filament.get("used_grams") is not None
            else filament.get("used_g")
        )

        try:
            total += max(0.0, float(value or 0.0))
        except (TypeError, ValueError):
            continue

    # Certains plateaux valides ont un poids non calculé (0)
    # par Bambuddy alors qu'ils sont bien réels : on les compte
    # comme "présents" via used_in_plate, avec un poids plancher
    # symbolique pour ne pas les faire disparaître de la détection.
    if total <= 0.0 and any_used_in_plate:
        return 0.1

    return total


async def _w3_autodetect_plate_ids(
    library_file_id: int,
) -> list[int]:
    """
    Détecte les plateaux réellement imprimables d'un fichier via
    la route dédiée /plates, qui donne le vrai nombre de plateaux
    du 3MF (contrairement à filament-requirements, qui répond
    used_in_plate=true pour n'importe quel plate_id demandé sur
    certains fichiers, y compris ceux qui n'existent pas).
    """
    try:
        plates_raw = await bambuddy_get(
            [f"/api/v1/library/files/{library_file_id}/plates"]
        )
    except Exception:
        return []

    plates_data = _w3_unwrap_data(plates_raw)

    if not isinstance(plates_data, dict):
        return []

    plates = plates_data.get("plates")

    if not isinstance(plates, list):
        return []

    detected: list[int] = []

    for plate in plates:
        if not isinstance(plate, dict):
            continue

        index = plate.get("index")

        try:
            detected.append(int(index))
        except (TypeError, ValueError):
            continue

    return sorted(set(detected))


@app.post("/api/mobile/slice-batches")

async def create_slice_batch(

    payload: SliceBatchCreateInput,

) -> dict[str, Any]:

    """

    Enregistre côté serveur un lot de plateaux tranchés, pour

    pouvoir y revenir plus tard et choisir/re-choisir quel

    plateau mettre en file, même après qu'un premier a déjà

    été imprimé.

    """

    ensure_w3_slice_batches_tables()



    if payload.plate_ids:
        plate_ids = sorted(set(payload.plate_ids))
    else:
        plate_ids = await _w3_autodetect_plate_ids(
            payload.library_file_id
        )

        if not plate_ids:
            raise HTTPException(
                status_code=422,
                detail=(
                    "Impossible d'identifier un plateau "
                    "imprimable dans le fichier préparé."
                ),
            )

    now = utc_now()



    with connect_db() as connection:

        cursor = connection.execute(

            """

            INSERT INTO w3_slice_batches (

                library_file_id, job_id, pipeline_id,

                pipeline_name, target_printer_id, plate_ids,

                filament_presets, ams_mapping, source_context,

                created_at

            )

            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)

            """,

            (

                payload.library_file_id,

                payload.job_id,

                payload.pipeline_id,

                payload.pipeline_name,

                payload.target_printer_id,

                json.dumps(plate_ids),

                json.dumps(payload.filament_presets),

                json.dumps(payload.ams_mapping),

                json.dumps(payload.source_context),

                now,

            ),

        )



        batch_id = cursor.lastrowid



        for plate_id in plate_ids:

            connection.execute(

                """

                INSERT INTO w3_slice_batch_plates (

                    batch_id, plate_id, status

                )

                VALUES (?, ?, 'available')

                """,

                (batch_id, plate_id),

            )



        connection.commit()



    return {

        "batch_id": batch_id,

        "plate_ids": plate_ids,

        "created_at": now,

    }





@app.get("/api/mobile/slice-batches")

async def list_slice_batches(

    library_file_id: int | None = None,

    limit: int = 20,

) -> dict[str, Any]:

    ensure_w3_slice_batches_tables()



    clean_limit = max(1, min(int(limit), 100))



    query = (

        "SELECT id, library_file_id, job_id, pipeline_id, "

        "pipeline_name, target_printer_id, plate_ids, "

        "filament_presets, ams_mapping, created_at "

        "FROM w3_slice_batches "

    )

    params: list[Any] = []



    if library_file_id is not None:

        query += "WHERE library_file_id = ? "

        params.append(library_file_id)



    query += "ORDER BY id DESC LIMIT ?"

    params.append(clean_limit)



    with connect_db() as connection:

        batch_rows = connection.execute(query, params).fetchall()

        batches = []



        for row in batch_rows:

            batch = dict(row)

            batch_id = batch["id"]



            batch["plate_ids"] = json.loads(batch["plate_ids"])

            batch["filament_presets"] = json.loads(

                batch["filament_presets"] or "null"

            )

            batch["ams_mapping"] = json.loads(

                batch["ams_mapping"] or "null"

            )



            plate_rows = connection.execute(

                """

                SELECT plate_id, queue_item_id, printed_at, status

                FROM w3_slice_batch_plates

                WHERE batch_id = ?

                ORDER BY plate_id

                """,

                (batch_id,),

            ).fetchall()



            batch["plates"] = [

                dict(plate_row) for plate_row in plate_rows

            ]



            batches.append(batch)



    return {"batches": batches, "count": len(batches)}





class QueueBatchPlateInput(BaseModel):

    printer_id: int | None = None





@app.post(

    "/api/mobile/slice-batches/{batch_id}/plates/{plate_id}/queue"

)

async def queue_slice_batch_plate(

    batch_id: int,

    plate_id: int,

    payload: QueueBatchPlateInput,

) -> dict[str, Any]:

    ensure_w3_slice_batches_tables()



    with connect_db() as connection:

        batch_row = connection.execute(

            """

            SELECT library_file_id, target_printer_id,

                   ams_mapping, plate_ids

            FROM w3_slice_batches

            WHERE id = ?

            """,

            (batch_id,),

        ).fetchone()



    if not batch_row:

        raise HTTPException(

            status_code=404,

            detail=f"Lot #{batch_id} introuvable.",

        )



    plate_ids = json.loads(batch_row["plate_ids"])



    if plate_id not in plate_ids:

        raise HTTPException(

            status_code=404,

            detail=(

                f"Le plateau {plate_id} ne fait pas "

                f"partie du lot #{batch_id}."

            ),

        )



    ams_mapping = json.loads(batch_row["ams_mapping"] or "[]")



    printer_id = (

        payload.printer_id

        or batch_row["target_printer_id"]

        or 1

    )



    queue_body = {

        "library_file_id": batch_row["library_file_id"],

        "printer_id": printer_id,

        "plate_id": plate_id,

        "ams_mapping": ams_mapping,

    }



    try:

        async with httpx.AsyncClient(timeout=15) as client:

            response = await client.post(

                "http://127.0.0.1:18110/api/mobile/queue/prepared",

                json=queue_body,

            )

            response_data = response.json()



            if response.status_code >= 400:

                raise HTTPException(

                    status_code=response.status_code,

                    detail=response_data.get(

                        "detail", "Échec de la mise en file."

                    ),

                )

    except HTTPException:

        raise

    except Exception as exc:

        raise HTTPException(

            status_code=502,

            detail=(

                "Impossible de contacter la mise en file "

                f"interne : {exc}"

            ),

        ) from exc



    queue_item_id = response_data.get("queue_item_id")



    with connect_db() as connection:

        connection.execute(

            """

            INSERT INTO w3_slice_batch_plates (

                batch_id, plate_id, queue_item_id, status

            )

            VALUES (?, ?, ?, 'queued')

            ON CONFLICT(batch_id, plate_id) DO UPDATE SET

                queue_item_id = excluded.queue_item_id,

                status = 'queued'

            """,

            (batch_id, plate_id, queue_item_id),

        )

        connection.commit()



    return {

        "batch_id": batch_id,

        "plate_id": plate_id,

        "queue_item_id": queue_item_id,

        "status": "queued",

    }





class MarkBatchPlatePrintedInput(BaseModel):

    printed: bool = True





@app.post(

    "/api/mobile/slice-batches/{batch_id}/plates/{plate_id}/mark-printed"

)

async def mark_slice_batch_plate_printed(

    batch_id: int,

    plate_id: int,

    payload: MarkBatchPlatePrintedInput,

) -> dict[str, Any]:

    ensure_w3_slice_batches_tables()



    now = utc_now() if payload.printed else None

    status = "printed" if payload.printed else "queued"



    with connect_db() as connection:

        connection.execute(

            """

            INSERT INTO w3_slice_batch_plates (

                batch_id, plate_id, printed_at, status

            )

            VALUES (?, ?, ?, ?)

            ON CONFLICT(batch_id, plate_id) DO UPDATE SET

                printed_at = excluded.printed_at,

                status = excluded.status

            """,

            (batch_id, plate_id, now, status),

        )

        connection.commit()



    return {

        "batch_id": batch_id,

        "plate_id": plate_id,

        "status": status,

        "printed_at": now,

    }



# WYLYN3D_ARMED_AMS_CONFIG_V1

W3_ARMED_CONFIG_WINDOW_MINUTES = 15
W3_ARMED_CONFIG_RETRY_SECONDS = 30


def ensure_w3_armed_ams_configs_table() -> None:
    with connect_db() as connection:
        connection.executescript(
            """
            CREATE TABLE IF NOT EXISTS w3_armed_ams_configs (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                spool_id INTEGER NOT NULL,
                ams_id INTEGER NOT NULL,
                tray_id INTEGER NOT NULL,
                tray_info_idx TEXT NOT NULL,
                tray_type TEXT NOT NULL,
                tray_sub_brands TEXT NOT NULL,
                tray_color TEXT NOT NULL,
                nozzle_temp_min INTEGER NOT NULL,
                nozzle_temp_max INTEGER NOT NULL,
                attempts INTEGER NOT NULL DEFAULT 0,
                status TEXT NOT NULL DEFAULT 'armed',
                created_at TEXT NOT NULL,
                expires_at TEXT NOT NULL,
                last_attempt_at TEXT
            );
            """
        )
        connection.commit()


def _w3_arm_ams_config(
    *,
    spool_id: int,
    ams_id: int,
    tray_id: int,
    tray_info_idx: str,
    tray_type: str,
    tray_sub_brands: str,
    tray_color: str,
    nozzle_temp_min: int,
    nozzle_temp_max: int,
) -> int:
    """
    Enregistre une configuration de slot AMS à réappliquer
    périodiquement pendant une fenêtre de temps, pour couvrir le
    cas où l'AMS écraserait la config au moment de l'insertion
    physique du filament tiers (comportement non garanti, non
    vérifié empiriquement — d'où cette réapplication en boucle
    plutôt qu'une détection précise de l'événement d'insertion).
    Un nouvel armement sur le même slot annule automatiquement
    tout armement encore actif sur ce même slot.
    """
    ensure_w3_armed_ams_configs_table()

    now = utc_now()
    expires = (
        datetime.now(timezone.utc)
        + timedelta(minutes=W3_ARMED_CONFIG_WINDOW_MINUTES)
    ).isoformat()

    with connect_db() as connection:
        connection.execute(
            """
            UPDATE w3_armed_ams_configs
            SET status = 'cancelled'
            WHERE ams_id = ? AND tray_id = ? AND status = 'armed'
            """,
            (ams_id, tray_id),
        )

        cursor = connection.execute(
            """
            INSERT INTO w3_armed_ams_configs (
                spool_id, ams_id, tray_id, tray_info_idx,
                tray_type, tray_sub_brands, tray_color,
                nozzle_temp_min, nozzle_temp_max,
                created_at, expires_at
            )
            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
            """,
            (
                spool_id, ams_id, tray_id, tray_info_idx,
                tray_type, tray_sub_brands, tray_color,
                nozzle_temp_min, nozzle_temp_max,
                now, expires,
            ),
        )

        connection.commit()
        return cursor.lastrowid


async def _w3_apply_armed_config(row: dict[str, Any]) -> bool:
    query = urlencode(
        {
            "tray_info_idx": row["tray_info_idx"],
            "tray_type": row["tray_type"],
            "tray_sub_brands": row["tray_sub_brands"],
            "tray_color": row["tray_color"],
            "nozzle_temp_min": row["nozzle_temp_min"],
            "nozzle_temp_max": row["nozzle_temp_max"],
        }
    )

    configure_path = (
        f"/api/v1/printers/{PRINTER_ID}/slots/"
        f"{row['ams_id']}/{row['tray_id']}/configure"
    )

    try:
        await bambuddy_request("POST", f"{configure_path}?{query}")
        return True
    except Exception:
        return False


async def _w3_armed_ams_configs_loop() -> None:
    ensure_w3_armed_ams_configs_table()

    while True:
        try:
            now_iso = utc_now()

            with connect_db() as connection:
                connection.execute(
                    """
                    UPDATE w3_armed_ams_configs
                    SET status = 'expired'
                    WHERE status = 'armed' AND expires_at < ?
                    """,
                    (now_iso,),
                )
                connection.commit()

                rows = connection.execute(
                    """
                    SELECT * FROM w3_armed_ams_configs
                    WHERE status = 'armed'
                    """
                ).fetchall()

            for row in rows:
                row_dict = dict(row)
                success = await _w3_apply_armed_config(row_dict)

                with connect_db() as connection:
                    connection.execute(
                        """
                        UPDATE w3_armed_ams_configs
                        SET attempts = attempts + 1,
                            last_attempt_at = ?
                        WHERE id = ?
                        """,
                        (utc_now(), row_dict["id"]),
                    )
                    connection.commit()

                print(
                    "WYLYN3D_ARMED_AMS_CONFIG_V1 "
                    f"id={row_dict['id']} "
                    f"ams={row_dict['ams_id']}/{row_dict['tray_id']} "
                    f"success={success} "
                    f"attempts={row_dict['attempts'] + 1}",
                    flush=True,
                )

        except Exception as exc:
            print(
                f"WYLYN3D_ARMED_AMS_CONFIG_V1 loop error: {exc}",
                flush=True,
            )

        await asyncio.sleep(W3_ARMED_CONFIG_RETRY_SECONDS)


@app.get("/api/spool/armed-configs")
async def list_armed_ams_configs() -> dict[str, Any]:
    ensure_w3_armed_ams_configs_table()

    with connect_db() as connection:
        rows = connection.execute(
            """
            SELECT * FROM w3_armed_ams_configs
            ORDER BY id DESC LIMIT 50
            """
        ).fetchall()

    return {"configs": [dict(row) for row in rows]}


@app.delete("/api/spool/armed-configs/{config_id}")
async def cancel_armed_ams_config(
    config_id: int,
) -> dict[str, Any]:
    ensure_w3_armed_ams_configs_table()

    with connect_db() as connection:
        connection.execute(
            """
            UPDATE w3_armed_ams_configs
            SET status = 'cancelled'
            WHERE id = ? AND status = 'armed'
            """,
            (config_id,),
        )
        connection.commit()

    return {"config_id": config_id, "status": "cancelled"}


@app.post("/api/tags/w3-metadata")
async def save_w3_tag_metadata(
    payload: W3TagMetadataInput,
) -> dict[str, Any]:
    try:
        uid = normalize_uid(payload.uid)
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail=str(exc),
        ) from exc

    if payload.spool_id <= 0:
        raise HTTPException(
            status_code=400,
            detail="spool_id invalide.",
        )

    ensure_w3_tag_metadata_table()

    color_hex = _w3_clean(payload.color_hex)
    if color_hex and not color_hex.startswith("#"):
        color_hex = "#" + color_hex

    with connect_db() as connection:
        connection.execute(
            "INSERT INTO w3_tag_metadata "
            "(uid, spool_id, brand, filament_type, color_name, color_hex, sku, updated_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(uid) DO UPDATE SET "
            "spool_id=excluded.spool_id,"
            "brand=excluded.brand,"
            "filament_type=excluded.filament_type,"
            "color_name=excluded.color_name,"
            "color_hex=excluded.color_hex,"
            "sku=excluded.sku,"
            "updated_at=excluded.updated_at",
            (
                uid,
                int(payload.spool_id),
                _w3_clean(payload.brand) or None,
                _w3_clean(payload.filament_type) or None,
                _w3_clean(payload.color_name) or None,
                color_hex or None,
                _w3_clean(payload.sku) or None,
                utc_now(),
            ),
        )
        connection.commit()

    return {
        "ok": True,
        "uid": uid,
        "w3_id": f"W3-{uid}",
        "spool_id": int(payload.spool_id),
    }


@app.get("/api/spools/w3/{w3_id}")
async def w3_spool_card(
    w3_id: str,
) -> dict[str, Any]:
    raw = _w3_clean(w3_id)

    if raw.upper().startswith("W3-"):
        raw = raw[3:]

    try:
        uid = normalize_uid(raw)
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail=str(exc),
        ) from exc

    ensure_w3_tag_metadata_table()

    alias = resolve_uid(uid)

    with connect_db() as connection:
        metadata_row = connection.execute(
            "SELECT uid, spool_id, brand, filament_type, color_name, "
            "color_hex, sku, updated_at "
            "FROM w3_tag_metadata WHERE uid = ?",
            (uid,),
        ).fetchone()

    metadata = dict(metadata_row) if metadata_row is not None else None

    spool_id = None
    if alias:
        spool_id = int(alias["spool_id"])
    elif metadata:
        spool_id = int(metadata["spool_id"])

    if not spool_id:
        raise HTTPException(
            status_code=404,
            detail=(
                "Ce tag Wylyn3D n'est pas encore associé "
                "à une bobine Bambuddy."
            ),
        )

    try:
        bambuddy_payload = await bambuddy_get(
            [
                "/api/v1/inventory/spools",
                "/api/v1/inventory/spools/",
            ]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=str(exc),
        ) from exc

    spools = _w3_spool_list(bambuddy_payload)

    current = next(
        (
            spool
            for spool in spools
            if int(spool.get("id") or 0) == spool_id
        ),
        None,
    )

    if not current:
        raise HTTPException(
            status_code=404,
            detail=f"Bobine Bambuddy #{spool_id} introuvable.",
        )

    current_key = _w3_product_key(current)

    identical_all = [
        spool
        for spool in spools
        if not spool.get("archived_at")
        and _w3_product_key(spool) == current_key
    ]

    active_identical = [
        spool
        for spool in identical_all
        if _w3_is_active_stock(spool)
    ]

    empty_identical = [
        spool
        for spool in identical_all
        if not _w3_is_active_stock(spool)
    ]

    current_remaining = _w3_remaining_grams(current)
    current_nominal = _w3_number(current.get("label_weight"), 0.0)

    current_pct = (
        (current_remaining / current_nominal) * 100.0
        if current_nominal > 0
        else 0.0
    )

    total_remaining = sum(
        _w3_remaining_grams(spool)
        for spool in active_identical
    )

    other_remaining = max(
        total_remaining
        - (
            current_remaining
            if _w3_is_active_stock(current)
            else 0.0
        ),
        0.0,
    )

    rgba = _w3_clean(current.get("rgba")).upper()
    derived_hex = "#" + rgba[:6] if len(rgba) >= 6 else ""

    brand = (
        _w3_clean(metadata.get("brand") if metadata else None)
        or _w3_clean(current.get("brand"))
    )

    material = _w3_clean(current.get("material"))
    subtype = _w3_clean(current.get("subtype"))

    filament_type = (
        _w3_clean(metadata.get("filament_type") if metadata else None)
        or " ".join(part for part in (material, subtype) if part)
    )

    color_name = (
        _w3_clean(metadata.get("color_name") if metadata else None)
        or _w3_clean(current.get("color_name"))
    )

    color_hex = (
        _w3_clean(metadata.get("color_hex") if metadata else None)
        or derived_hex
    )

    current_is_empty = not _w3_is_active_stock(current)

    return {
        "w3_id": f"W3-{uid}",
        "uid": uid,
        "spool_id": spool_id,
        "brand": brand,
        "filament_type": filament_type,
        "material": material,
        "subtype": subtype,
        "color_name": color_name,
        "color_hex": color_hex,
        "sku": _w3_clean(metadata.get("sku")) if metadata else "",
        "slicer_filament": _w3_clean(current.get("slicer_filament")),
        "slicer_filament_name": _w3_clean(
            current.get("slicer_filament_name")
        ),
        "nominal_weight_g": round(current_nominal, 1),
        "current_remaining_g": round(current_remaining, 1),
        "remaining_pct": round(
            max(0.0, min(current_pct, 100.0)),
            1,
        ),
        "current_is_empty": current_is_empty,
        "other_remaining_g": round(other_remaining, 1),
        "total_remaining_g": round(total_remaining, 1),
        "identical_spool_count": len(active_identical),
        "active_identical_spool_count": len(active_identical),
        "empty_identical_spool_count": len(empty_identical),
        "storage_location": _w3_clean(
            current.get("storage_location")
        ),
        "last_used": current.get("last_used"),
        "active_group_spool_ids": [
            int(spool.get("id"))
            for spool in active_identical
            if spool.get("id") is not None
        ],
        "empty_group_spool_ids": [
            int(spool.get("id"))
            for spool in empty_identical
            if spool.get("id") is not None
        ],
        "group_spool_ids": [
            int(spool.get("id"))
            for spool in identical_all
            if spool.get("id") is not None
        ],
        "group_rule": (
            "brand+material+subtype+slicer_filament+rgba"
        ),
        "empty_threshold_g": W3_EMPTY_EPSILON_G,
        "archival_recommended": current_is_empty,
        "source": "Bambuddy",
    }



# WYLYN3D_EMPTY_LIFECYCLE_V1
#
# Archivage automatique prudent :
# - Bambuddy reste la source de vérité.
# - seuil réel d'archivage : ~0 g ;
# - archivage uniquement après une transition observée >0 g -> 0 g ;
# - les anciennes bobines déjà à 0 lors de l'installation ne sont
#   jamais archivées automatiquement par surprise.

W3_AUTO_ARCHIVE_ZERO_G = 0.01
W3_EMPTY_LIFECYCLE_INTERVAL_SECONDS = 60

w3_empty_lifecycle_task: asyncio.Task | None = None

w3_empty_lifecycle_status: dict[str, Any] = {
    "running": False,
    "last_scan_at": None,
    "last_error": None,
    "last_archived_spool_id": None,
    "last_archived_at": None,
    "interval_seconds": W3_EMPTY_LIFECYCLE_INTERVAL_SECONDS,
    "archive_threshold_g": W3_AUTO_ARCHIVE_ZERO_G,
}


def ensure_w3_empty_lifecycle_table() -> None:
    with connect_db() as connection:
        connection.execute(
            "CREATE TABLE IF NOT EXISTS w3_empty_lifecycle ("
            "spool_id INTEGER PRIMARY KEY,"
            "last_remaining_g REAL NOT NULL,"
            "was_positive INTEGER NOT NULL DEFAULT 0,"
            "first_seen_at TEXT NOT NULL,"
            "last_seen_at TEXT NOT NULL,"
            "archived_by_wylyn_at TEXT"
            ")"
        )
        connection.commit()


def _w3_lifecycle_read(
    spool_id: int,
) -> dict[str, Any] | None:
    ensure_w3_empty_lifecycle_table()

    with connect_db() as connection:
        row = connection.execute(
            "SELECT spool_id, last_remaining_g, was_positive, "
            "first_seen_at, last_seen_at, archived_by_wylyn_at "
            "FROM w3_empty_lifecycle WHERE spool_id = ?",
            (spool_id,),
        ).fetchone()

    return dict(row) if row is not None else None


def _w3_lifecycle_upsert(
    spool_id: int,
    remaining_g: float,
    was_positive: bool,
    archived_by_wylyn_at: str | None = None,
) -> None:
    ensure_w3_empty_lifecycle_table()

    now = utc_now()

    with connect_db() as connection:
        existing = connection.execute(
            "SELECT first_seen_at, archived_by_wylyn_at "
            "FROM w3_empty_lifecycle WHERE spool_id = ?",
            (spool_id,),
        ).fetchone()

        first_seen = (
            existing["first_seen_at"]
            if existing is not None
            else now
        )

        previous_archive = (
            existing["archived_by_wylyn_at"]
            if existing is not None
            else None
        )

        connection.execute(
            "INSERT INTO w3_empty_lifecycle "
            "(spool_id, last_remaining_g, was_positive, first_seen_at, "
            "last_seen_at, archived_by_wylyn_at) "
            "VALUES (?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(spool_id) DO UPDATE SET "
            "last_remaining_g=excluded.last_remaining_g,"
            "was_positive=excluded.was_positive,"
            "last_seen_at=excluded.last_seen_at,"
            "archived_by_wylyn_at=excluded.archived_by_wylyn_at",
            (
                spool_id,
                float(remaining_g),
                1 if was_positive else 0,
                first_seen,
                now,
                archived_by_wylyn_at or previous_archive,
            ),
        )
        connection.commit()


async def w3_empty_lifecycle_scan(
    apply_archive: bool = True,
) -> dict[str, Any]:
    ensure_w3_empty_lifecycle_table()

    payload = await bambuddy_get(
        [
            "/api/v1/inventory/spools",
            "/api/v1/inventory/spools/",
        ]
    )

    spools = _w3_spool_list(payload)

    observed = 0
    positive = 0
    baseline_zero: list[int] = []
    transitions_to_zero: list[int] = []
    archived: list[int] = []
    skipped_invalid: list[int] = []

    for spool in spools:
        spool_id = int(spool.get("id") or 0)

        if spool_id <= 0:
            continue

        label_weight = _w3_number(
            spool.get("label_weight"),
            0.0,
        )

        if label_weight <= 0:
            skipped_invalid.append(spool_id)
            continue

        remaining = _w3_remaining_grams(spool)
        observed += 1

        previous = _w3_lifecycle_read(spool_id)

        previously_positive = bool(
            previous
            and previous.get("was_positive")
        )

        is_positive = (
            remaining > W3_AUTO_ARCHIVE_ZERO_G
        )

        if is_positive:
            positive += 1

            _w3_lifecycle_upsert(
                spool_id=spool_id,
                remaining_g=remaining,
                was_positive=True,
            )
            continue

        if not previously_positive:
            baseline_zero.append(spool_id)

            _w3_lifecycle_upsert(
                spool_id=spool_id,
                remaining_g=remaining,
                was_positive=False,
            )
            continue

        transitions_to_zero.append(spool_id)

        if apply_archive:
            await bambuddy_request(
                "POST",
                (
                    "/api/v1/inventory/spools/"
                    f"{spool_id}/archive"
                ),
            )

            archived_at = utc_now()

            _w3_lifecycle_upsert(
                spool_id=spool_id,
                remaining_g=remaining,
                was_positive=True,
                archived_by_wylyn_at=archived_at,
            )

            archived.append(spool_id)

            w3_empty_lifecycle_status[
                "last_archived_spool_id"
            ] = spool_id
            w3_empty_lifecycle_status[
                "last_archived_at"
            ] = archived_at

            print(
                "[Wylyn3D EmptyLifecycle] "
                f"Bambuddy #{spool_id} archivée "
                f"après transition à {remaining:.3f} g."
            )

    w3_empty_lifecycle_status["last_scan_at"] = utc_now()
    w3_empty_lifecycle_status["last_error"] = None

    return {
        "observed": observed,
        "positive": positive,
        "baseline_zero": baseline_zero,
        "transitions_to_zero": transitions_to_zero,
        "archived": archived,
        "skipped_invalid": skipped_invalid,
        "apply_archive": apply_archive,
        "archive_threshold_g": W3_AUTO_ARCHIVE_ZERO_G,
    }


async def w3_empty_lifecycle_loop() -> None:
    w3_empty_lifecycle_status["running"] = True

    try:
        while True:
            try:
                await w3_empty_lifecycle_scan(
                    apply_archive=True,
                )
            except asyncio.CancelledError:
                raise
            except Exception as exc:
                w3_empty_lifecycle_status[
                    "last_error"
                ] = str(exc)

                print(
                    "[Wylyn3D EmptyLifecycle] Erreur :",
                    exc,
                )

            await asyncio.sleep(
                W3_EMPTY_LIFECYCLE_INTERVAL_SECONDS
            )
    finally:
        w3_empty_lifecycle_status["running"] = False


@app.on_event("startup")
async def start_w3_empty_lifecycle() -> None:
    global w3_empty_lifecycle_task

    ensure_w3_empty_lifecycle_table()

    if (
        w3_empty_lifecycle_task is None
        or w3_empty_lifecycle_task.done()
    ):
        w3_empty_lifecycle_task = asyncio.create_task(
            w3_empty_lifecycle_loop()
        )


@app.on_event("shutdown")
async def stop_w3_empty_lifecycle() -> None:
    global w3_empty_lifecycle_task

    if w3_empty_lifecycle_task is None:
        return

    w3_empty_lifecycle_task.cancel()

    try:
        await w3_empty_lifecycle_task
    except asyncio.CancelledError:
        pass

    w3_empty_lifecycle_task = None


@app.get("/api/inventory/empty-lifecycle/status")
async def get_w3_empty_lifecycle_status() -> dict[str, Any]:
    ensure_w3_empty_lifecycle_table()

    with connect_db() as connection:
        rows = connection.execute(
            "SELECT spool_id, last_remaining_g, was_positive, "
            "first_seen_at, last_seen_at, archived_by_wylyn_at "
            "FROM w3_empty_lifecycle ORDER BY spool_id"
        ).fetchall()

    return {
        **w3_empty_lifecycle_status,
        "observations": [
            dict(row)
            for row in rows
        ],
    }


@app.post("/api/inventory/empty-lifecycle/scan")
async def run_w3_empty_lifecycle_scan(
    apply: bool = False,
) -> dict[str, Any]:
    return await w3_empty_lifecycle_scan(
        apply_archive=apply,
    )



# WYLYN3D_COMBINED_NDEF_BUILDER_V1
#
# Construit un NDEF multi-record SANS écrire le tag :
#   1) URI Wylyn3D (pour le téléphone)
#   2) MIME application/opentag3d fourni par Bambuddy
#   3) MIME application/vnd.wylyn3d.spool+json
#
# Important : on ne recopie PAS le Capability Container (page 3)
# provenant de Bambuddy. Le writer physique devra conserver le CC
# réel du NTAG détecté.

import json as _w3_json

W3_WEB_BASE = W3_WEB_PUBLIC_URL

W3_NTAG215_USER_BYTES = 504
W3_CUSTOM_MIME = b"application/vnd.wylyn3d.spool+json"
W3_OPENTAG_MIME = b"application/opentag3d"


class W3CombinedNdefPreviewInput(BaseModel):
    spool_id: int = Field(gt=0)
    uid: str
    opentag_ndef_data_hex: str


def _w3_parse_type2_ndef_image(
    image_hex: str,
) -> dict[str, Any]:
    try:
        raw = bytes.fromhex(
            "".join(str(image_hex).split())
        )
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail="ndef_data_hex Bambuddy invalide.",
        ) from exc

    if len(raw) < 8:
        raise HTTPException(
            status_code=400,
            detail="Image NDEF Bambuddy trop courte.",
        )

    cc = raw[:4]
    pos = 4

    while pos < len(raw):
        tlv_type = raw[pos]
        pos += 1

        if tlv_type == 0x00:
            continue

        if tlv_type == 0xFE:
            break

        if pos >= len(raw):
            break

        first_len = raw[pos]
        pos += 1

        if first_len == 0xFF:
            if pos + 2 > len(raw):
                raise HTTPException(
                    status_code=400,
                    detail="TLV NDEF étendu tronqué.",
                )
            tlv_len = int.from_bytes(
                raw[pos:pos + 2],
                "big",
            )
            pos += 2
        else:
            tlv_len = first_len

        value = raw[pos:pos + tlv_len]
        pos += tlv_len

        if tlv_type == 0x03:
            if len(value) != tlv_len:
                raise HTTPException(
                    status_code=400,
                    detail="Record NDEF Bambuddy tronqué.",
                )
            return {
                "cc": cc,
                "ndef_message": value,
                "raw": raw,
            }

    raise HTTPException(
        status_code=400,
        detail="Aucun TLV NDEF trouvé dans ndef_data_hex.",
    )


def _w3_parse_single_sr_record(
    message: bytes,
) -> dict[str, Any]:
    if len(message) < 4:
        raise HTTPException(
            status_code=400,
            detail="Record NDEF OpenTag3D trop court.",
        )

    header = message[0]
    sr = bool(header & 0x10)
    il = bool(header & 0x08)

    if not sr or il:
        raise HTTPException(
            status_code=400,
            detail=(
                "Format NDEF OpenTag3D inattendu "
                "(SR requis, IL non géré)."
            ),
        )

    type_len = message[1]
    payload_len = message[2]
    pos = 3

    type_bytes = message[pos:pos + type_len]
    pos += type_len

    payload = message[pos:pos + payload_len]
    pos += payload_len

    if len(type_bytes) != type_len or len(payload) != payload_len:
        raise HTTPException(
            status_code=400,
            detail="Record NDEF OpenTag3D tronqué.",
        )

    if pos != len(message):
        raise HTTPException(
            status_code=400,
            detail=(
                "Bambuddy n'a pas fourni exactement "
                "un record OpenTag3D."
            ),
        )

    if type_bytes != W3_OPENTAG_MIME:
        raise HTTPException(
            status_code=400,
            detail=(
                "MIME Bambuddy inattendu : "
                + type_bytes.decode(
                    "ascii",
                    errors="replace",
                )
            ),
        )

    return {
        "header": header,
        "type": type_bytes,
        "payload": payload,
    }


def _w3_make_sr_record(
    *,
    mb: bool,
    me: bool,
    tnf: int,
    type_bytes: bytes,
    payload: bytes,
) -> bytes:
    if len(type_bytes) > 255 or len(payload) > 255:
        raise HTTPException(
            status_code=400,
            detail="Record SR trop grand.",
        )

    header = (
        (0x80 if mb else 0)
        | (0x40 if me else 0)
        | 0x10
        | (tnf & 0x07)
    )

    return (
        bytes(
            [
                header,
                len(type_bytes),
                len(payload),
            ]
        )
        + type_bytes
        + payload
    )


def _w3_uri_record(
    uri: str,
    *,
    mb: bool,
    me: bool,
) -> bytes:
    # Code URI NFC 0x03 = "http://".
    if uri.startswith("http://"):
        prefix_code = 0x03
        remainder = uri[len("http://"):]
    else:
        prefix_code = 0x00
        remainder = uri

    payload = (
        bytes([prefix_code])
        + remainder.encode("utf-8")
    )

    return _w3_make_sr_record(
        mb=mb,
        me=me,
        tnf=0x01,
        type_bytes=b"U",
        payload=payload,
    )



# WYLYN3D_NDEF_WEIGHT_TEXT_V3
def _w3_phone_field(value, max_bytes: int = 64) -> str:
    value = (
        str(value or "")
        .replace("|", "/")
        .replace("\r", " ")
        .replace("\n", " ")
        .strip()
    )

    raw = value.encode("utf-8")[:max_bytes]

    return raw.decode(
        "utf-8",
        errors="ignore",
    ).strip()


def _w3_trim_last_utf8(value: str) -> str:
    if not value:
        return value

    return value[:-1].rstrip()


def _w3_phone_text(
    brand,
    material,
    color,
    remaining_g,
    max_text_bytes: int = 45,
) -> str:
    remaining = max(
        0,
        min(
            99999,
            int(round(float(remaining_g))),
        ),
    )

    brand_text = _w3_phone_field(brand) or "?"
    material_text = _w3_phone_field(material) or "?"
    color_text = _w3_phone_field(color) or "?"

    def render():
        return (
            f"W3|{brand_text}"
            f"|{material_text}"
            f"|{color_text}"
            f"|{remaining:05d}g"
        )

    # On preserve en priorite la matiere.
    while len(render().encode("utf-8")) > max_text_bytes:
        if len(color_text) > 1:
            color_text = _w3_trim_last_utf8(color_text)
            continue

        if len(brand_text) > 1:
            brand_text = _w3_trim_last_utf8(brand_text)
            continue

        if len(material_text) > 1:
            material_text = _w3_trim_last_utf8(material_text)
            continue

        raise HTTPException(
            status_code=400,
            detail="Texte NFC telephone impossible a compacter.",
        )

    return render()


def _w3_weight_text_record(
    brand,
    material,
    color,
    remaining_g: float,
    *,
    mb: bool,
    me: bool,
    max_text_bytes: int = 45,
) -> bytes:
    text = _w3_phone_text(
        brand,
        material,
        color,
        remaining_g,
        max_text_bytes,
    )

    payload = (
        b"\x02fr"
        + text.encode("utf-8")
    )

    return _w3_make_sr_record(
        mb=mb,
        me=me,
        tnf=0x01,
        type_bytes=b"T",
        payload=payload,
    )


def _w3_tlv_wrap(message: bytes) -> bytes:
    n = len(message)

    if n < 0xFF:
        return (
            bytes([0x03, n])
            + message
            + b"\xFE"
        )

    if n > 0xFFFF:
        raise HTTPException(
            status_code=400,
            detail="Message NDEF trop grand.",
        )

    return (
        b"\x03\xFF"
        + n.to_bytes(2, "big")
        + message
        + b"\xFE"
    )


def _w3_ascii_field(
    payload: bytes,
    start: int,
    length: int,
) -> str:
    return (
        payload[start:start + length]
        .split(b"\x00", 1)[0]
        .decode("utf-8", errors="replace")
        .rstrip()
    )


def _w3_decode_opentag_core(
    payload: bytes,
) -> dict[str, Any]:
    if len(payload) < 0x66:
        return {
            "payload_bytes": len(payload),
            "decode_warning": "Payload Core incomplet.",
        }

    version_raw = int.from_bytes(
        payload[0x00:0x02],
        "big",
    )

    diameter_um = int.from_bytes(
        payload[0x5C:0x5E],
        "big",
    )

    target_weight = int.from_bytes(
        payload[0x5E:0x60],
        "big",
    )

    rgba = payload[0x4B:0x4F].hex().upper()

    return {
        "payload_bytes": len(payload),
        "version_raw": version_raw,
        "version": f"{version_raw / 1000:.3f}",
        "material": _w3_ascii_field(
            payload,
            0x02,
            5,
        ),
        "modifier": _w3_ascii_field(
            payload,
            0x07,
            5,
        ),
        "manufacturer": _w3_ascii_field(
            payload,
            0x1B,
            16,
        ),
        "color_name": _w3_ascii_field(
            payload,
            0x2B,
            32,
        ),
        "rgba": rgba,
        "diameter_mm": round(
            diameter_um / 1000,
            3,
        ),
        "target_weight_g": target_weight,
    }


@app.post("/api/nfc/combined-ndef/preview")
async def w3_combined_ndef_preview(
    payload: W3CombinedNdefPreviewInput,
) -> dict[str, Any]:
    try:
        uid = normalize_uid(payload.uid)
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail=str(exc),
        ) from exc

    parsed = _w3_parse_type2_ndef_image(
        payload.opentag_ndef_data_hex
    )

    opentag = _w3_parse_single_sr_record(
        parsed["ndef_message"]
    )

    ensure_w3_tag_metadata_table()

    with connect_db() as connection:
        metadata_row = connection.execute(
            "SELECT uid, spool_id, brand, filament_type, "
            "color_name, color_hex, sku, updated_at "
            "FROM w3_tag_metadata WHERE uid = ?",
            (uid,),
        ).fetchone()

    metadata = (
        dict(metadata_row)
        if metadata_row is not None
        else {}
    )
    if int(metadata.get("spool_id") or 0) != int(payload.spool_id):
        metadata = {}

    bambuddy_payload = await bambuddy_get(
        [
            "/api/v1/inventory/spools",
            "/api/v1/inventory/spools/",
        ]
    )

    spools = _w3_spool_list(
        bambuddy_payload
    )

    spool = next(
        (
            item
            for item in spools
            if int(item.get("id") or 0)
            == int(payload.spool_id)
        ),
        None,
    )

    if spool is None:
        raise HTTPException(
            status_code=404,
            detail=(
                f"Bobine Bambuddy "
                f"#{payload.spool_id} introuvable."
            ),
        )

    material = _w3_clean(
        spool.get("material")
    )
    subtype = _w3_clean(
        spool.get("subtype")
    )

    filament_type = (
        _w3_clean(
            metadata.get("filament_type")
        )
        or " ".join(
            x
            for x in (
                material,
                subtype,
            )
            if x
        )
    )

    rgba = _w3_clean(
        spool.get("rgba")
    ).upper()

    derived_hex = (
        "#" + rgba[:6]
        if len(rgba) >= 6
        else ""
    )

    w3_id = f"W3-{uid}"
    uri = f"{W3_WEB_BASE}/spool/{w3_id}"

    remaining_g = round(
        _w3_remaining_grams(spool),
        2,
    )

    core_weight_g = round(
        max(
            _w3_number(
                spool.get("core_weight"),
                0.0,
            ),
            0.0,
        ),
        2,
    )


    static_payload = {
        "w3_id": w3_id,
        "bambuddy_id": int(
            payload.spool_id
        ),
        "brand": (
            _w3_clean(
                metadata.get("brand")
            )
            or _w3_clean(
                spool.get("brand")
            )
        ),
        "type": filament_type,
        "color": (
            _w3_clean(
                metadata.get("color_name")
            )
            or _w3_clean(
                spool.get("color_name")
            )
        ),
        "hex": (
            _w3_clean(
                metadata.get("color_hex")
            )
            or derived_hex
        ),
        "sku": _w3_clean(
            metadata.get("sku")
        ),
        "core_weight_g": core_weight_g,
    }

    static_json = _w3_json.dumps(
        static_payload,
        ensure_ascii=False,
        separators=(",", ":"),
    ).encode("utf-8")

    uri_record = _w3_uri_record(
        uri,
        mb=False,
        me=False,
    )

    opentag_record = _w3_make_sr_record(
        mb=False,
        me=False,
        tnf=0x02,
        type_bytes=W3_OPENTAG_MIME,
        payload=opentag["payload"],
    )

    w3_record = _w3_make_sr_record(
        mb=False,
        me=True,
        tnf=0x02,
        type_bytes=W3_CUSTOM_MIME,
        payload=static_json,
    )

    phone_record = None

    # Cherche automatiquement le texte le plus complet
    # qui laisse les pages 112..127 libres pour W3W1.
    for phone_text_bytes in range(45, 11, -1):
        candidate_phone = _w3_weight_text_record(
            static_payload.get("brand"),
            static_payload.get("type"),
            static_payload.get("color"),
            remaining_g,
            mb=True,
            me=False,
            max_text_bytes=phone_text_bytes,
        )

        candidate_message = (
            candidate_phone
            + uri_record
            + opentag_record
            + w3_record
        )

        candidate_tlv = _w3_tlv_wrap(
            candidate_message
        )

        candidate_padded = candidate_tlv + (
            b"\x00"
            * ((-len(candidate_tlv)) % 4)
        )

        if len(candidate_padded) <= 432:
            phone_record = candidate_phone
            break

    if phone_record is None:
        raise HTTPException(
            status_code=409,
            detail=(
                "NDEF trop grand meme apres "
                "compactage du texte telephone."
            ),
        )

    message = (
        phone_record
        + uri_record
        + opentag_record
        + w3_record
    )

    user_tlv = _w3_tlv_wrap(
        message
    )

    padded = user_tlv + (
        b"\x00"
        * ((-len(user_tlv)) % 4)
    )

    fits = (
        len(padded)
        <= W3_NTAG215_USER_BYTES
    )

    start_page = 4
    page_count = len(padded) // 4
    end_page = (
        start_page
        + page_count
        - 1
        if page_count
        else start_page
    )

    return {
        "ok": True,
        "write_performed": False,
        "w3_id": w3_id,
        "uid": uid,
        "spool_id": int(payload.spool_id),
        "uri": uri,
        "records": [
            {
                "order": 1,
                "kind": "URI",
                "purpose": "phone",
                "bytes": len(uri_record),
            },
            {
                "order": 2,
                "kind": "MIME",
                "type": (
                    W3_OPENTAG_MIME.decode()
                ),
                "purpose": "interoperability",
                "bytes": len(opentag_record),
            },
            {
                "order": 3,
                "kind": "MIME",
                "type": (
                    W3_CUSTOM_MIME.decode()
                ),
                "purpose": "wylyn3d-static-metadata",
                "bytes": len(w3_record),
            },
        ],
        "opentag_core": (
            _w3_decode_opentag_core(
                opentag["payload"]
            )
        ),
        "bambuddy_capability_container_hex": (
            parsed["cc"].hex().upper()
        ),
        "preserve_real_tag_capability_container": True,
        "ndef_message_bytes": len(message),
        "user_tlv_bytes": len(user_tlv),
        "padded_write_bytes": len(padded),
        "ntag215_user_capacity_bytes": (
            W3_NTAG215_USER_BYTES
        ),
        "fits_ntag215": fits,
        "write_start_page": start_page,
        "write_end_page": end_page,
        "static_metadata": static_payload,
        "write_user_data_hex": (
            padded.hex()
        ),
    }


# WYLYN3D_NFC_WRITE_BRIDGE_V1
#
# Flux :
# Bambuddy write_tag
#   -> heartbeat
#   -> native_status
#   -> ESP32 GET /api/nfc/write-job/{uid}
#   -> écriture + vérification physique
#   -> ESP32 POST /api/nfc/write-result
#   -> Bambuddy /spoolbuddy/nfc/write-result


class W3NfcWriteResultInput(BaseModel):
    spool_id: int = Field(gt=0)
    uid: str
    success: bool
    message: str | None = None


def _w3_pending_write_payload_dict() -> dict[str, Any] | None:
    if native_status.get("pending_command") != "write_tag":
        return None

    raw = native_status.get("pending_write_payload")

    if isinstance(raw, dict):
        return raw

    if isinstance(raw, str):
        try:
            parsed = _w3_json.loads(raw)
        except Exception:
            return None

        if isinstance(parsed, dict):
            return parsed

    return None


@app.get("/api/nfc/write-job/{uid}")
async def w3_nfc_write_job(
    uid: str,
) -> dict[str, Any]:
    try:
        normalized_uid = normalize_uid(uid)
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail=str(exc),
        ) from exc

    pending = _w3_pending_write_payload_dict()

    if pending is None:
        return {
            "pending": False,
            "uid": normalized_uid,
        }

    try:
        spool_id = int(pending["spool_id"])
        opentag_hex = str(
            pending["ndef_data_hex"]
        )
    except (KeyError, TypeError, ValueError) as exc:
        raise HTTPException(
            status_code=409,
            detail=(
                "Commande write_tag Bambuddy "
                "incomplète ou invalide."
            ),
        ) from exc

    preview = await w3_combined_ndef_preview(
        W3CombinedNdefPreviewInput(
            uid=normalized_uid,
            spool_id=spool_id,
            opentag_ndef_data_hex=opentag_hex,
        )
    )

    if not preview.get("fits_ntag215"):
        raise HTTPException(
            status_code=409,
            detail=(
                "Le NDEF combiné dépasse "
                "la capacité du NTAG215."
            ),
        )

    # R2: a single-tag job must be reserved durably before the HTTP response.
    with connect_db() as _w3_guard_db:
        _w3_guard_db.execute("BEGIN IMMEDIATE")
        _w3_uid_guard.claim_write_lease(
            _w3_guard_db, normalized_uid, "single_write", spool_id, 0,
        )
        _w3_guard_db.commit()

    return {
        "pending": True,
        "uid": normalized_uid,
        "spool_id": spool_id,
        "w3_id": preview["w3_id"],
        "write_start_page": (
            preview["write_start_page"]
        ),
        "write_end_page": (
            preview["write_end_page"]
        ),
        "write_bytes": (
            preview["padded_write_bytes"]
        ),
        "write_user_data_hex": (
            preview["write_user_data_hex"]
        ),
    }


@app.post("/api/nfc/write-result")
async def w3_nfc_write_result(
    payload: W3NfcWriteResultInput,
) -> dict[str, Any]:
    try:
        uid = normalize_uid(payload.uid)
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail=str(exc),
        ) from exc

    pending = _w3_pending_write_payload_dict()

    if pending is None:
        raise HTTPException(
            status_code=409,
            detail=(
                "Aucune commande write_tag "
                "Bambuddy n'est actuellement active."
            ),
        )

    try:
        expected_spool_id = int(
            pending["spool_id"]
        )
    except (KeyError, TypeError, ValueError) as exc:
        raise HTTPException(
            status_code=409,
            detail=(
                "Commande write_tag Bambuddy "
                "invalide."
            ),
        ) from exc

    if expected_spool_id != payload.spool_id:
        raise HTTPException(
            status_code=409,
            detail=(
                f"Bobine inattendue : "
                f"reçu #{payload.spool_id}, "
                f"attendu #{expected_spool_id}."
            ),
        )

    result = await bambuddy_request(
        "POST",
        "/api/v1/spoolbuddy/nfc/write-result",
        {
            "device_id": SPOOLBUDDY_DEVICE_ID,
            "spool_id": payload.spool_id,
            "tag_uid": uid,
            "success": payload.success,
            "message": payload.message,
        },
    )

    # Bambuddy vient d'acquitter la commande.
    # On évite que l'ESP32 récupère à nouveau
    # le même job avant le heartbeat suivant.
    native_status["pending_command"] = None
    native_status["pending_write_payload"] = None
    # R2: only release a single-write lease after Bambuddy ACK.
    with connect_db() as _w3_guard_db:
        _w3_guard_db.execute("BEGIN IMMEDIATE")
        _w3_uid_guard.finish_write_lease(
            _w3_guard_db, uid, "single_write", payload.spool_id, 0,
        )
        _w3_guard_db.commit()

    return {
        "status": "ok",
        "uid": uid,
        "spool_id": payload.spool_id,
        "success": payload.success,
        "bambuddy": result,
    }


# WYLYN3D_DUAL_NTAG_SERVER_V1B


class W3DualNfcWriteResultInput(BaseModel):
    side: str
    spool_id: int = Field(gt=0)
    uid: str
    success: bool
    message: str | None = None
    job_token: str | None = None


# WYLYN3D_DUAL_EVENT_BRIDGE_V1
class W3DualNfcEventInput(BaseModel):
    side: str
    uid: str | None = None
    level: str = Field(min_length=1, max_length=20)
    code: str = Field(min_length=1, max_length=80)
    message: str | None = Field(default=None, max_length=500)



def _w3_ensure_dual_table() -> None:
    with connect_db() as connection:
        connection.execute(
            """
            CREATE TABLE IF NOT EXISTS
                dual_tag_write_sessions (
                    spool_id INTEGER PRIMARY KEY,

                    left_uid TEXT,
                    left_verified INTEGER NOT NULL DEFAULT 0,

                    right_uid TEXT,
                    right_verified INTEGER NOT NULL DEFAULT 0,

                    completed INTEGER NOT NULL DEFAULT 0,
                    updated_at TEXT NOT NULL,

                    required_tags INTEGER NOT NULL DEFAULT 2,
                    primary_side TEXT,

                    -- 1 = ancien flux refill : ancienne bobine
                    --     potentiellement finalisee/archivee.
                    -- 0 = attribution a bobine existante :
                    --     recuperer le tag uniquement.
                    finalize_recycled INTEGER NOT NULL DEFAULT 1,

                    event_level TEXT,
                    event_code TEXT,
                    event_side TEXT,
                    event_uid TEXT,
                    event_message TEXT,
                    event_at TEXT,

                    left_event_level TEXT,
                    left_event_code TEXT,
                    left_event_uid TEXT,
                    left_event_message TEXT,
                    left_event_at TEXT,

                    right_event_level TEXT,
                    right_event_code TEXT,
                    right_event_uid TEXT,
                    right_event_message TEXT,
                    right_event_at TEXT
                )
            """
        )

        existing_columns = {
            row[1]
            for row in connection.execute(
                "PRAGMA table_info(dual_tag_write_sessions)"
            ).fetchall()
        }

        migrations = {
            "required_tags":
                "INTEGER NOT NULL DEFAULT 2",
            "primary_side":
                "TEXT",
            "finalize_recycled":
                "INTEGER NOT NULL DEFAULT 1",
        }

        for column_name, definition in migrations.items():
            if column_name not in existing_columns:
                connection.execute(
                    "ALTER TABLE dual_tag_write_sessions "
                    f"ADD COLUMN {column_name} {definition}"
                )

        # Colonnes evenementielles historiques.
        for column_name in (
            "event_level",
            "event_code",
            "event_side",
            "event_uid",
            "event_message",
            "event_at",
            "left_event_level",
            "left_event_code",
            "left_event_uid",
            "left_event_message",
            "left_event_at",
            "right_event_level",
            "right_event_code",
            "right_event_uid",
            "right_event_message",
            "right_event_at",
        ):
            if column_name not in existing_columns:
                connection.execute(
                    "ALTER TABLE dual_tag_write_sessions "
                    f"ADD COLUMN {column_name} TEXT"
                )

        connection.commit()


def _w3_dual_side(side: str) -> str:
    side = side.strip().lower()

    if side not in ("left", "right"):
        raise HTTPException(
            status_code=400,
            detail="side doit être 'left' ou 'right'.",
        )

    return side



def _w3_dual_session(
    spool_id: int,
) -> dict[str, Any]:
    _w3_ensure_dual_table()

    with connect_db() as connection:
        connection.execute(
            """
            INSERT OR IGNORE INTO
                dual_tag_write_sessions (
                    spool_id,
                    updated_at
                )
            VALUES (?, ?)
            """,
            (spool_id, utc_now()),
        )

        connection.commit()

        row = connection.execute(
            """
            SELECT *
            FROM dual_tag_write_sessions
            WHERE spool_id = ?
            """,
            (spool_id,),
        ).fetchone()

    return dict(row)


def _w3_dual_claim_single_side(
    spool_id: int,
    side: str,
) -> dict[str, Any]:
    """
    En mode 1 tag, le premier lecteur admissible devient le
    lecteur primaire de la session.

    UPDATE conditionnel pour eviter que LEFT et RIGHT puissent
    gagner simultanement.
    """
    side = _w3_dual_side(side)

    session = _w3_dual_session(spool_id)

    required_tags = int(
        session.get("required_tags") or 2
    )

    if required_tags != 1:
        return session

    current = session.get("primary_side")

    if current in ("left", "right"):
        return session

    with connect_db() as connection:
        connection.execute(
            """
            UPDATE dual_tag_write_sessions
            SET
                primary_side = ?,
                updated_at = ?
            WHERE spool_id = ?
              AND required_tags = 1
              AND (
                    primary_side IS NULL
                    OR primary_side = ''
              )
            """,
            (
                side,
                utc_now(),
                spool_id,
            ),
        )
        connection.commit()

    return _w3_dual_session(spool_id)



def _w3_dual_rearm_if_completed(
    spool_id: int,
) -> dict[str, Any]:
    session = _w3_dual_session(spool_id)

    if not session.get("completed"):
        return session

    with connect_db() as connection:
        connection.execute(
            """
            UPDATE dual_tag_write_sessions
            SET
                left_uid = NULL,
                left_verified = 0,
                right_uid = NULL,
                right_verified = 0,
                completed = 0,
                primary_side = NULL,

                event_level = NULL,
                event_code = NULL,
                event_side = NULL,
                event_uid = NULL,
                event_message = NULL,
                event_at = NULL,

                left_event_level = NULL,
                left_event_code = NULL,
                left_event_uid = NULL,
                left_event_message = NULL,
                left_event_at = NULL,

                right_event_level = NULL,
                right_event_code = NULL,
                right_event_uid = NULL,
                right_event_message = NULL,
                right_event_at = NULL,

                updated_at = ?
            WHERE spool_id = ?
            """,
            (
                utc_now(),
                spool_id,
            ),
        )
        connection.commit()

    return _w3_dual_session(spool_id)


def _w3_dual_record_event(
    spool_id: int,
    side: str,
    uid: str | None,
    level: str,
    code: str,
    message: str | None,
) -> dict[str, Any]:
    side = _w3_dual_side(side)
    level = level.strip().lower()
    code = code.strip().lower()

    if level not in ("info", "warning", "error"):
        raise HTTPException(
            status_code=400,
            detail="level doit être info, warning ou error.",
        )

    _w3_dual_session(spool_id)

    now = utc_now()

    with connect_db() as connection:
        connection.execute(
            f"""
            UPDATE dual_tag_write_sessions
            SET
                {side}_event_level = ?,
                {side}_event_code = ?,
                {side}_event_uid = ?,
                {side}_event_message = ?,
                {side}_event_at = ?,
                updated_at = ?
            WHERE spool_id = ?
            """,
            (
                level,
                code,
                uid,
                message,
                now,
                now,
                spool_id,
            ),
        )
        connection.commit()

    return _w3_dual_session(spool_id)

def _w3_dual_mark_verified(
    spool_id: int,
    side: str,
    uid: str,
) -> dict[str, Any]:
    side = _w3_dual_side(side)

    session = _w3_dual_session(spool_id)

    other = (
        "right"
        if side == "left"
        else "left"
    )

    old_uid = session[f"{side}_uid"]
    other_uid = session[f"{other}_uid"]

    if (
        session[f"{side}_verified"]
        and old_uid
        and old_uid != uid
    ):
        raise HTTPException(
            status_code=409,
            detail=(
                f"{side} déjà vérifié avec "
                f"{old_uid}."
            ),
        )

    if other_uid == uid:
        raise HTTPException(
            status_code=409,
            detail="Même UID des deux côtés.",
        )

    existing = w3_nfc_authoritative.conflict_for_mark(uid, spool_id)

    if (
        existing
        and int(existing["spool_id"])
        != spool_id
    ):
        raise HTTPException(
            status_code=409,
            detail=(
                f"UID {uid} déjà lié à "
                f"la bobine #{existing['spool_id']}."
            ),
        )

    with connect_db() as connection:
        connection.execute(
            f"""
            UPDATE dual_tag_write_sessions
            SET
                {side}_uid = ?,
                {side}_verified = 1,
                {side}_event_level = NULL,
                {side}_event_code = NULL,
                {side}_event_uid = NULL,
                {side}_event_message = NULL,
                {side}_event_at = NULL,
                updated_at = ?
            WHERE spool_id = ?
            """,
            (uid, utc_now(), spool_id),
        )
        connection.commit()

    return _w3_dual_session(spool_id)


@app.get("/api/nfc/dual/status")
async def w3_dual_status() -> dict[str, Any]:
    pending = _w3_pending_write_payload_dict()

    if pending is None:
        return {"pending": False}

    spool_id = int(pending["spool_id"])

    return {
        "pending": True,
        "spool_id": spool_id,
        "session": _w3_dual_session(spool_id),
    }


@app.get("/api/nfc/dual/write-job/{side}/{uid}")

async def w3_dual_write_job(
    side: str,
    uid: str,
) -> dict[str, Any]:
    side = _w3_dual_side(side)
    uid = normalize_uid(uid)

    pending = _w3_pending_write_payload_dict()

    if pending is None:
        return {
            "pending": False,
            "side": side,
            "uid": uid,
        }

    spool_id = int(pending["spool_id"])

    session = _w3_dual_rearm_if_completed(
        spool_id
    )

    required_tags = int(
        session.get("required_tags") or 2
    )

    if required_tags not in (1, 2):
        raise HTTPException(
            status_code=500,
            detail="required_tags invalide.",
        )

    # En mode 1 tag, un lecteur deja choisi est exclusif.
    if required_tags == 1:
        primary_side = session.get("primary_side")

        if (
            primary_side in ("left", "right")
            and primary_side != side
        ):
            return {
                "pending": False,
                "ignored_side": True,
                "side": side,
                "primary_side": primary_side,
                "spool_id": spool_id,
                "session": session,
            }

    if session[f"{side}_verified"]:
        return {
            "pending": False,
            "already_verified": True,
            "side": side,
            "uid": session[f"{side}_uid"],
            "spool_id": spool_id,
            "session": session,
        }

    other = (
        "right"
        if side == "left"
        else "left"
    )

    if session[f"{other}_uid"] == uid:
        raise HTTPException(
            status_code=409,
            detail="Même UID des deux côtés.",
        )

    # Ownership/recyclage AVANT de reserver le lecteur.
    await w3_nfc_authoritative.guard_job(
        side,
        uid,
        spool_id,
    )

    opentag_hex = str(
        pending["ndef_data_hex"]
    )

    preview = await w3_combined_ndef_preview(
        W3CombinedNdefPreviewInput(
            uid=uid,
            spool_id=spool_id,
            opentag_ndef_data_hex=opentag_hex,
        )
    )

    if not preview["fits_ntag215"]:
        raise HTTPException(
            status_code=409,
            detail="NDEF trop grand pour NTAG215.",
        )

    if required_tags == 1:
        session = _w3_dual_claim_single_side(
            spool_id,
            side,
        )

        if session.get("primary_side") != side:
            return {
                "pending": False,
                "ignored_side": True,
                "side": side,
                "primary_side":
                    session.get("primary_side"),
                "spool_id": spool_id,
                "session": session,
            }

    job_token = await w3_nfc_authoritative.issue(
        side,
        uid,
        spool_id,
        preview,
    )

    session = _w3_dual_session(spool_id)

    return {
        "job_token": job_token,
        "pending": True,
        "side": side,
        "uid": uid,
        "spool_id": spool_id,
        "required_tags": required_tags,
        "primary_side": session.get("primary_side"),
        "w3_id": preview["w3_id"],
        "write_start_page":
            preview["write_start_page"],
        "write_end_page":
            preview["write_end_page"],
        "write_bytes":
            preview["padded_write_bytes"],
        "write_user_data_hex":
            preview["write_user_data_hex"],
        "session": session,
    }


@app.post("/api/nfc/dual/event")
async def w3_dual_event(
    payload: W3DualNfcEventInput,
) -> dict[str, Any]:
    side = _w3_dual_side(payload.side)

    uid = None
    if payload.uid:
        uid = normalize_uid(payload.uid)

    pending = _w3_pending_write_payload_dict()

    if pending is None:
        raise HTTPException(
            status_code=409,
            detail="Aucun write_tag Bambuddy actif.",
        )

    spool_id = int(pending["spool_id"])

    session = _w3_dual_record_event(
        spool_id=spool_id,
        side=side,
        uid=uid,
        level=payload.level,
        code=payload.code,
        message=payload.message,
    )

    return {
        "status": "event_recorded",
        "spool_id": spool_id,
        "bambuddy_notified": False,
        "session": session,
    }


@app.post("/api/nfc/dual/write-result")

async def w3_dual_write_result(
    payload: W3DualNfcWriteResultInput,
) -> dict[str, Any]:
    w3_nfc_authoritative.guard_result(payload)

    side = _w3_dual_side(payload.side)
    uid = normalize_uid(payload.uid)

    pending = _w3_pending_write_payload_dict()

    if pending is None:
        raise HTTPException(
            status_code=409,
            detail="Aucun write_tag Bambuddy actif.",
        )

    expected_spool = int(
        pending["spool_id"]
    )

    if expected_spool != payload.spool_id:
        raise HTTPException(
            status_code=409,
            detail=(
                f"Bobine #{payload.spool_id} reçue, "
                f"#{expected_spool} attendue."
            ),
        )

    if not payload.success:
        return {
            "status": "retry_required",
            "side": side,
            "spool_id": payload.spool_id,
            "bambuddy_notified": False,
            "session": _w3_dual_session(
                payload.spool_id
            ),
        }

    session = _w3_dual_mark_verified(
        payload.spool_id,
        side,
        uid,
    )

    required_tags = int(
        session.get("required_tags") or 2
    )

    if required_tags == 1:
        primary_side = session.get("primary_side")

        if primary_side not in ("left", "right"):
            raise HTTPException(
                status_code=409,
                detail="Lecteur primaire 1-tag absent.",
            )

        if primary_side != side:
            raise HTTPException(
                status_code=409,
                detail=(
                    "Résultat reçu depuis le mauvais "
                    "lecteur en mode 1 tag."
                ),
            )

        ready = bool(
            session[f"{primary_side}_verified"]
        )

    elif required_tags == 2:
        primary_side = "left"

        ready = bool(
            session["left_verified"]
            and session["right_verified"]
        )

    else:
        raise HTTPException(
            status_code=500,
            detail="required_tags invalide.",
        )

    if not ready:
        waiting = (
            "right"
            if not session["right_verified"]
            else "left"
        )

        return {
            "status": "waiting_for_second_tag",
            "verified_side": side,
            "waiting_for": waiting,
            "bambuddy_notified": False,
            "session": session,
        }

    left_uid = session["left_uid"]
    right_uid = session["right_uid"]

    primary_uid = session[
        f"{primary_side}_uid"
    ]

    if not primary_uid:
        raise HTTPException(
            status_code=409,
            detail="UID primaire vérifié absent.",
        )

    aliases = await _w3_rebind_verified_dual_tags(
        spool_id=payload.spool_id,
        left_uid=left_uid,
        right_uid=right_uid,
    )

    bambuddy_result = await bambuddy_request(
        "POST",
        "/api/v1/spoolbuddy/nfc/write-result",
        {
            "device_id":
                SPOOLBUDDY_DEVICE_ID,
            "spool_id":
                payload.spool_id,
            "tag_uid":
                primary_uid,
            "success":
                True,
            "message": (
                "Wylyn3D single NTAG verified"
                if required_tags == 1
                else "Wylyn3D dual NTAG verified"
            ),
        },
    )

    with connect_db() as connection:
        connection.execute(
            """
            UPDATE dual_tag_write_sessions
            SET
                completed = 1,
                updated_at = ?
            WHERE spool_id = ?
            """,
            (
                utc_now(),
                payload.spool_id,
            ),
        )
        connection.commit()

    await w3_nfc_authoritative.complete(
        payload.spool_id
    )

    # Les vrais flux refill historiques conservent leur
    # finalisation. "Attribuer NFC" ne doit JAMAIS vider/
    # archiver l'ancien proprietaire d'un tag.
    finalize_recycled = int(
        session["finalize_recycled"]
        if session.get("finalize_recycled") is not None
        else 1
    )

    recycled_finalize = None
    recycled_finalize_error = None

    if finalize_recycled:
        try:
            recycled_finalize = (
                await w3_nfc_authoritative
                .finalize_recycled_owners(
                    payload.spool_id
                )
            )
        except Exception as exc:
            recycled_finalize_error = str(exc)

            print(
                "[W3 NFC] Finalisation ancienne bobine "
                "a reprendre : "
                f"new_spool={payload.spool_id} "
                f"error={exc}"
            )
    else:
        recycled_finalize = {
            "skipped": True,
            "reason": "existing_spool_assignment",
        }

    # P21D: the double physical ACK + Bambuddy confirmation already succeeded.
    # Registry failure must not make the HMI re-send a verified NFC result.
    try:
        _w3_p21d_mark_encoded(payload.spool_id)
    except Exception as exc:
        print(f'[W3 P21D] registry encoded update requires recovery spool={payload.spool_id}: {exc}')

    native_status["pending_command"] = None
    native_status["pending_write_payload"] = None

    alias_uid = None

    if required_tags == 2:
        alias_uid = right_uid

    return {
        "status": "complete",
        "spool_id": payload.spool_id,
        "tag_count": required_tags,
        "primary_side": primary_side,
        "primary_uid": primary_uid,
        "alias_uid": alias_uid,
        "aliases": aliases,
        "bambuddy": bambuddy_result,
        "recycled_finalize": recycled_finalize,
        "recycled_finalize_error":
            recycled_finalize_error,
        "session": _w3_dual_session(
            payload.spool_id
        ),
    }


@app.delete("/api/nfc/dual/session/{spool_id}")
async def w3_dual_reset(
    spool_id: int,
) -> dict[str, Any]:
    _w3_ensure_dual_table()

    with connect_db() as connection:
        connection.execute(
            """
            DELETE FROM dual_tag_write_sessions
            WHERE spool_id = ?
            """,
            (spool_id,),
        )
        connection.commit()

    return {
        "status": "reset",
        "spool_id": spool_id,
    }


@app.websocket("/ws")
async def websocket_endpoint(
    websocket: WebSocket,
):
    # Phase 5B: une socket sans session navigateur ne doit pas recevoir
    # la telemetrie apres activation. Le jeton ESP reste accepte.
    from w3_web_guard import websocket_allowed as _w3_ws_allowed
    if not _w3_ws_allowed(websocket, CONFIG_PATH, DB_PATH, _w3_station_authenticated):
        await websocket.close(code=1008)
        return
    await websocket.accept()
    websocket_clients.add(websocket)

    await websocket.send_json(
        {
            "event": "state",
            "data": get_station_state(),
        }
    )

    try:
        while True:
            await websocket.receive_text()
    except WebSocketDisconnect:
        websocket_clients.discard(
            websocket
        )


# ============================================================
# API mobile Wylyn3D — MakerWorld, lecture et résolution
# ============================================================

class MobileMakerWorldResolveInput(BaseModel):
    url: str = Field(
        min_length=1,
        max_length=2048,
    )


@app.get("/api/mobile/makerworld/status")
async def mobile_makerworld_status() -> Any:
    try:
        return await bambuddy_get(
            [
                "/api/v1/makerworld/status",
            ]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=str(exc),
        ) from exc


@app.get("/api/mobile/makerworld/recent-imports")
async def mobile_makerworld_recent_imports(
    limit: int = 10,
) -> Any:
    if limit < 1 or limit > 50:
        raise HTTPException(
            status_code=400,
            detail=(
                "La limite doit être comprise "
                "entre 1 et 50."
            ),
        )

    try:
        return await bambuddy_get(
            [
                (
                    "/api/v1/makerworld/"
                    f"recent-imports?limit={limit}"
                ),
            ]
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=str(exc),
        ) from exc



# ============================================================================
# WYLYN3D_MODEL_THUMBNAIL_V1
#
# Proxy visuel uniquement.
#
# Le navigateur ne reçoit :
# - ni la clé API Bambuddy ;
# - ni le stream-token Bambuddy.
#
# Aucun tranchage, aucune queue et aucune commande imprimante.
# ============================================================================

@app.get("/api/mobile/makerworld/library/{file_id}/thumbnail")
async def mobile_makerworld_library_thumbnail(
    file_id: int,
) -> Response:
    if file_id <= 0:
        raise HTTPException(
            status_code=400,
            detail="Identifiant de fichier invalide.",
        )

    auth_headers = {
        "X-API-Key": BAMBUDDY_KEY,
        "Accept": "application/json",
    }

    try:
        async with httpx.AsyncClient(
            timeout=8.0,
        ) as client:
            token_response = await client.post(
                (
                    f"{BAMBUDDY_URL}"
                    "/api/v1/printers/camera/stream-token"
                ),
                headers=auth_headers,
            )

            if token_response.status_code >= 400:
                raise HTTPException(
                    status_code=502,
                    detail=(
                        "Bambuddy a refusé la création "
                        "du stream-token."
                    ),
                )

            try:
                token_payload = token_response.json()
            except ValueError as exc:
                raise HTTPException(
                    status_code=502,
                    detail=(
                        "Réponse stream-token Bambuddy "
                        "non JSON."
                    ),
                ) from exc

            token = (
                token_payload.get("token")
                if isinstance(token_payload, dict)
                else None
            )

            if not isinstance(token, str) or not token:
                raise HTTPException(
                    status_code=502,
                    detail=(
                        "Bambuddy n'a pas fourni "
                        "de stream-token valide."
                    ),
                )

            image_response = await client.get(
                (
                    f"{BAMBUDDY_URL}"
                    f"/api/v1/library/files/{file_id}/thumbnail"
                ),
                params={
                    "token": token,
                },
                headers={
                    "Accept": "image/*",
                },
            )

    except HTTPException:
        raise

    except httpx.RequestError as exc:
        raise HTTPException(
            status_code=502,
            detail=(
                "Impossible de joindre Bambuddy "
                "pour la miniature."
            ),
        ) from exc

    if image_response.status_code == 404:
        raise HTTPException(
            status_code=404,
            detail="Miniature Bambuddy introuvable.",
        )

    if image_response.status_code >= 400:
        raise HTTPException(
            status_code=502,
            detail=(
                "Bambuddy a refusé la miniature "
                f"(HTTP {image_response.status_code})."
            ),
        )

    content_type = (
        image_response.headers
        .get("content-type", "")
        .split(";", 1)[0]
        .strip()
        .lower()
    )

    if not content_type.startswith("image/"):
        raise HTTPException(
            status_code=502,
            detail=(
                "Bambuddy n'a pas renvoyé une image."
            ),
        )

    return Response(
        content=image_response.content,
        media_type=content_type,
        headers={
            "Cache-Control": "private, max-age=300",
            "X-Content-Type-Options": "nosniff",
        },
    )


@app.get("/api/mobile/pipelines")
async def mobile_pipelines() -> Any:
    # W3_P27E_NO_PHANTOM_PRINTER_20261028
    # Aucun profil P1S predefini dans une installation vierge.
    # Les vrais pipelines Bambuddy doivent etre valides avant impression.
    return {"pipelines": [], "configured": False,
            "reason": "printer_not_configured" if PRINTER_ID <= 0 else "pipeline_not_validated"}


@app.post("/api/mobile/makerworld/resolve")
async def mobile_makerworld_resolve(
    payload: MobileMakerWorldResolveInput,
) -> Any:
    url = payload.url.strip()

    if not url:
        raise HTTPException(
            status_code=400,
            detail="L'URL MakerWorld est vide.",
        )

    if (
        "makerworld.com" not in url.lower()
        and "makerworld.com.cn" not in url.lower()
    ):
        raise HTTPException(
            status_code=400,
            detail=(
                "Cette adresse ne semble pas être "
                "une URL MakerWorld."
            ),
        )

    try:
        return await bambuddy_request(
            "POST",
            "/api/v1/makerworld/resolve",
            {
                "url": url,
            },
        )
    except Exception as exc:
        raise HTTPException(
            status_code=502,
            detail=str(exc),
        ) from exc
# WYLYN3D_MOBILE_MAKERWORLD_IMPORT_ROUTER_V1
app.include_router(
    build_mobile_makerworld_import_router(
        bambuddy_url=BAMBUDDY_URL,
        bambuddy_key=BAMBUDDY_KEY,
    )
)
# WYLYN3D_MOBILE_PIPELINE_ELIGIBILITY_ROUTER_V1
app.include_router(
    build_mobile_pipeline_eligibility_router(
        bambuddy_url=BAMBUDDY_URL,
        bambuddy_key=BAMBUDDY_KEY,
        configured_printer_id=PRINTER_ID,  # W3_P27G_NO_PHANTOM_AMS_20261028
    )
)


# WYLYN3D_OFFLINE_RECOVERY_BRIDGE_V1
from offline_recovery import router as w3_offline_recovery_router
app.include_router(w3_offline_recovery_router)


# WYLYN3D_P1S_LIGHT_CONTROL_V1
from mobile_printer_light import router as mobile_printer_light_router
app.include_router(mobile_printer_light_router)


# WYLYN3D_BAMBUDDY_QUEUE_MANAGER_V1
from mobile_queue_management import router as mobile_queue_management_router
app.include_router(mobile_queue_management_router)


# WYLYN3D_ARCHIVE_CLEANUP_MANAGER_V1
from mobile_archive_management import router as mobile_archive_management_router
app.include_router(mobile_archive_management_router)

# WYLYN3D_REAL_NFC_DEMO_V1
from mobile_real_nfc_demo import (
    router as real_nfc_demo_router,
    session_router as nfc_session_router,
)

app.include_router(real_nfc_demo_router)
app.include_router(nfc_session_router)



# ===== NOUVELLES ROUTES 
# MAKERWORLD (batch + 
# suivi) =====

@app.post("/api/makerworld/import_batch")
async def import_batch(payload: dict):
    # 1. Resoudre le lien
    async with httpx.AsyncClient() as client:
        resolve_resp = await client.post("http://localhost:18110", json={"url": payload.get("url")})
    if resolve_resp.status_code != 200:
        raise HTTPException(400, f"Erreur interne {resolve_resp.text}")
    
    resolved = resolve_resp.json()
    instances = resolved.get("design", {}).get("instances", [])
    if not instances:
        instances = resolved.get("instances", [])
    if not instances:
        raise HTTPException(400, f"Aucun plateau trouve. Structure recue: {resolved}")
    
    # 2. Creer le projet
    conn = connect_db()
    cursor = conn.cursor()
    cursor.execute("INSERT INTO w3_mw_projects (model_id, model_title, import_url) VALUES (?, ?, ?)",
                   (resolved.get("model_id"), resolved["design"]["title"], payload.get("url")))
    project_id = cursor.lastrowid
    
    for inst in instances:
        profile_id = inst.get("profile_id")
        cursor.execute("INSERT INTO w3_mw_plates (project_id, profile_id) VALUES (?, ?)", (project_id, profile_id))
        conn.commit()
    
    conn.close()
    return {"project_id": project_id, "message": f"{len(instances)} plateau(x) importe(s)"}







# WYLYN3D_NFC_AUTHORITATIVE_1831
from w3_nfc_authoritative import install as _w3_install_1831
w3_nfc_authoritative = _w3_install_1831(app, globals())


# WYLYN3D_EXTERNAL_READ_ONLY_V1841
class W3ExternalReadOnlyCreateInput(BaseModel):
    confirmed: bool = False
    uid: str
    protocol: str
    side: str | None = None
    brand: str
    material: str
    subtype: str | None = None
    color_name: str
    color_hex: str | None = None
    core_name: str | None = None
    core_catalog_id: int | None = None
    core_weight_g: int = Field(ge=0, le=5000)
    gross_weight_g: float = Field(gt=0, le=100000)
    nominal_weight_g: int = Field(default=1000, gt=0, le=10000)


@app.post("/api/station/nfc/external-create")
async def w3_external_read_only_create(
    payload: W3ExternalReadOnlyCreateInput,
) -> dict[str, Any]:
    if not payload.confirmed:
        raise HTTPException(status_code=409, detail="Confirmation utilisateur requise.")

    uid = normalize_uid(payload.uid)
    protocol = str(payload.protocol or "").strip()
    if not protocol:
        raise HTTPException(status_code=422, detail="Protocole NFC externe requis.")

    regular = resolve_uid(uid)
    if regular:
        raise HTTPException(
            status_code=409,
            detail=f"UID déjà associé comme tag Wylyn3D à la bobine #{regular['spool_id']}.",
        )
    existing = resolve_external_uid(uid)
    if existing:
        raise HTTPException(
            status_code=409,
            detail=f"UID externe déjà associé à la bobine #{existing['spool_id']}.",
        )

    created = await quick_create_spool(
        QuickSpoolCreateInput(
            material=payload.material,
            subtype=payload.subtype,
            color_name=payload.color_name,
            rgba=payload.color_hex,
            brand=payload.brand,
            label_weight=payload.nominal_weight_g,
            core_weight=payload.core_weight_g,
            use_station_weight=False,
            gross_weight_g=payload.gross_weight_g,
            tag_type="EXTERNAL_READ_ONLY",
            associate_detected_tags=False,
            queue_nfc_write=False,
        )
    )

    spool_id = int(created.get("spool_id") or 0)
    if spool_id <= 0:
        raise HTTPException(status_code=502, detail="Création Bambuddy sans identifiant.")

    metadata = {
        "brand": payload.brand,
        "material": payload.material,
        "subtype": payload.subtype,
        "color_name": payload.color_name,
        "color_hex": payload.color_hex,
        "core_name": payload.core_name,
        "core_catalog_id": payload.core_catalog_id,
        "nominal_weight_g": payload.nominal_weight_g,
    }
    now = utc_now()
    try:
        with connect_db() as connection:
            connection.execute(
                """
                INSERT INTO w3_external_tag_aliases (
                    uid, spool_id, protocol, read_only, source_side,
                    metadata_json, created_at, updated_at
                ) VALUES (?, ?, ?, 1, ?, ?, ?, ?)
                """,
                (
                    uid,
                    spool_id,
                    protocol,
                    (payload.side or "").strip() or None,
                    json.dumps(metadata, ensure_ascii=False, separators=(",", ":")),
                    now,
                    now,
                ),
            )
            connection.commit()
    except Exception as exc:
        with contextlib.suppress(Exception):
            await bambuddy_request("DELETE", f"/api/v1/inventory/spools/{spool_id}")
        raise HTTPException(
            status_code=500,
            detail=f"Création annulée : association du tag externe impossible ({exc}).",
        ) from exc

    return {
        "status": "created_external_read_only",
        "spool_id": spool_id,
        "uid": uid,
        "protocol": protocol,
        "read_only": True,
        "nfc_queued": False,
        "spool": created.get("spool"),
        "calculation": created.get("calculation"),
    }


async def _w3_probe_catalog_prefill(decoded: dict[str, Any]) -> dict[str, Any]:
    protocol = str(decoded.get("protocol") or "").strip()
    brand = _product_clean(decoded.get("brand"))
    material = _product_clean(decoded.get("material"))
    subtype = _product_clean(decoded.get("subtype"))
    color_name = _product_clean(decoded.get("color_name"))
    color_hex = _product_clean(decoded.get("color_hex"))
    nominal = int(_w3_number(decoded.get("nominal_weight_g"), 1000.0) or 1000)
    core_hint = int(_w3_number(decoded.get("empty_spool_weight_g"), 0.0) or 0)

    result = {
        "ready": False,
        "protocol": protocol or None,
        "brand": brand or None,
        "material": material or None,
        "subtype": subtype or None,
        "color_name": color_name or None,
        "color_hex": color_hex or None,
        "nominal_weight_g": nominal,
        "core_weight_hint_g": core_hint if core_hint > 0 else None,
    }
    if not (protocol and brand and material):
        return result

    try:
        colors_raw = await bambuddy_get(["/api/v1/inventory/colors"])
        spools_raw = await bambuddy_get(["/api/v1/inventory/spools"])
    except Exception:
        return result

    colors = colors_raw if isinstance(colors_raw, list) else []
    spools = spools_raw if isinstance(spools_raw, list) else []
    variants = _product_build_variants(colors, spools)

    base = [
        row for row in variants
        if _product_norm(row.get("brand")) == _product_norm(brand)
        and _product_norm(row.get("material")) == _product_norm(material)
    ]
    if subtype:
        exact_subtype = [
            row for row in base
            if _product_norm(row.get("subtype")) == _product_norm(subtype)
        ]
        if exact_subtype:
            base = exact_subtype

    wanted_hex = _product_norm(color_hex).lstrip("#")
    chosen = None
    if wanted_hex:
        for row in base:
            if _product_norm(row.get("color_hex")).lstrip("#") == wanted_hex:
                chosen = row
                break
    if chosen is None and color_name:
        for row in base:
            if _product_norm(row.get("color_name")) == _product_norm(color_name):
                chosen = row
                break

    if chosen is None:
        return result

    result.update({
        "ready": True,
        "brand": chosen.get("brand") or brand,
        "material": chosen.get("material") or material,
        "subtype": chosen.get("subtype") or subtype or None,
        "color_name": chosen.get("color_name") or color_name or None,
        "color_hex": chosen.get("color_hex") or color_hex or None,
    })
    return result


# WYLYN3D_NFC_UNIVERSAL_PROBE_V1
# Read-only diagnostic decoder. No DB writes, no Bambuddy writes, no tag writes.
# The ESP32 remains the RF transport; this Bridge layer normalizes protocol data.

W3_BAMBU_KDF_SALT = bytes([
    0x9A, 0x75, 0x9C, 0xF2, 0xC4, 0xF7, 0xCA, 0xFF,
    0x22, 0x2C, 0xB9, 0x76, 0x9B, 0x41, 0xBC, 0x96,
])
W3_BAMBU_KDF_INFO = b"RFID-A\x00"
W3_TIGERTAG_MAGIC = {
    0x6C41A2E1: "TigerTag Init",
    0x5BF59264: "TigerTag",
    0xBC0FCB97: "TigerTag+",
}

# V1.8.42 — petit registre embarque pour les identifiants documentes dans la
# specification TigerTag. Il permet un fonctionnement local pour les valeurs
# les plus courantes sans transformer le Bridge en dependance cloud. Les IDs
# inconnus restent exposes tels quels dans le diagnostic au lieu d'etre inventes.
W3_TIGERTAG_MATERIAL_SEED = {
    0x954B: "PLA",
    0x6025: "PLA High Speed",
    0x5042: "ABS",
    0xBF92: "ABS-GF",
}
W3_TIGERTAG_ASPECT_SEED = {
    0x15: "Clear",
    0x5C: "Silk",
    0x68: "Basic",
    0x7B: "Wood",
    0x86: "Matt",
}
W3_TIGERTAG_TYPE_SEED = {
    0x8E: "Filament",
    0xAD: "Resin",
}
W3_TIGERTAG_DIAMETER_SEED = {
    0x38: 1.75,
    0xDD: 2.85,
}
W3_TIGERTAG_BRAND_SEED = {
    0xC5DC: "Polymaker",
    0x8933: "Bambu Lab",
    0x694C: "Creality",
    0x4E19: "Rosa3D",
    0xBBFA: "3DXTech",
    0xBBDA: "eSun",
    0xBE94: "R3D",
    0xCA91: "Sunlu",
}
W3_TIGERTAG_UNIT_SEED = {
    0x15: "g",
    0x23: "Kg",
    0x4F: "L",
    0x3E: "cl",
}


class W3NfcUniversalProbeInput(BaseModel):
    side: str | None = None
    uid: str
    technology: str
    tag_kind: str | None = None
    sel_res: int | None = None
    user_data_hex: str | None = None
    mifare_blocks: dict[str, str] | None = None


def _w3_probe_hkdf_sha256(
    ikm: bytes,
    length: int,
    *,
    salt: bytes,
    info: bytes,
) -> bytes:
    prk = hmac.new(salt, ikm, hashlib.sha256).digest()
    out = bytearray()
    previous = b""
    counter = 1
    while len(out) < length:
        previous = hmac.new(
            prk,
            previous + info + bytes([counter]),
            hashlib.sha256,
        ).digest()
        out.extend(previous)
        counter += 1
        if counter > 255:
            raise ValueError("HKDF output too long")
    return bytes(out[:length])


def _w3_probe_bambu_keys(uid: str) -> list[bytes]:
    normalized = normalize_uid(uid)
    if len(normalized) != 8:
        raise HTTPException(
            status_code=400,
            detail="Un tag Bambu MIFARE Classic doit avoir un UID de 4 octets.",
        )
    try:
        uid_bytes = bytes.fromhex(normalized)
    except ValueError as exc:
        raise HTTPException(status_code=400, detail="UID Bambu invalide.") from exc
    raw = _w3_probe_hkdf_sha256(
        uid_bytes,
        16 * 6,
        salt=W3_BAMBU_KDF_SALT,
        info=W3_BAMBU_KDF_INFO,
    )
    return [raw[i * 6:(i + 1) * 6] for i in range(16)]


@app.get("/api/station/nfc/probe/bambu-keys/{uid}")
async def w3_nfc_probe_bambu_keys(uid: str) -> dict[str, Any]:
    normalized = normalize_uid(uid)
    keys = _w3_probe_bambu_keys(normalized)
    # V1 probe only needs sectors 0 and 1 (blocks 1,2,4,5,6).
    return {
        "uid": normalized,
        "read_only": True,
        "sector0_key": keys[0].hex().upper(),
        "sector1_key": keys[1].hex().upper(),
    }


def _w3_probe_clean_ascii(data: bytes) -> str:
    return (
        data.split(b"\x00", 1)[0]
        .decode("utf-8", errors="replace")
        .strip()
    )


def _w3_probe_parse_ndef_records(user_data: bytes) -> list[dict[str, Any]]:
    pos = 0
    ndef: bytes | None = None
    while pos < len(user_data):
        tlv_type = user_data[pos]
        pos += 1
        if tlv_type == 0x00:
            continue
        if tlv_type == 0xFE:
            break
        if pos >= len(user_data):
            break
        first_len = user_data[pos]
        pos += 1
        if first_len == 0xFF:
            if pos + 2 > len(user_data):
                break
            tlv_len = int.from_bytes(user_data[pos:pos + 2], "big")
            pos += 2
        else:
            tlv_len = first_len
        if pos + tlv_len > len(user_data):
            break
        value = user_data[pos:pos + tlv_len]
        pos += tlv_len
        if tlv_type == 0x03:
            ndef = value
            break
    if ndef is None:
        return []

    records: list[dict[str, Any]] = []
    pos = 0
    while pos < len(ndef):
        if pos + 2 > len(ndef):
            break
        header = ndef[pos]
        pos += 1
        type_len = ndef[pos]
        pos += 1
        sr = bool(header & 0x10)
        il = bool(header & 0x08)
        me = bool(header & 0x40)
        tnf = header & 0x07

        if sr:
            if pos >= len(ndef):
                break
            payload_len = ndef[pos]
            pos += 1
        else:
            if pos + 4 > len(ndef):
                break
            payload_len = int.from_bytes(ndef[pos:pos + 4], "big")
            pos += 4

        id_len = 0
        if il:
            if pos >= len(ndef):
                break
            id_len = ndef[pos]
            pos += 1

        total = type_len + id_len + payload_len
        if pos + total > len(ndef):
            break

        type_bytes = ndef[pos:pos + type_len]
        pos += type_len
        record_id = ndef[pos:pos + id_len]
        pos += id_len
        payload = ndef[pos:pos + payload_len]
        pos += payload_len

        records.append({
            "tnf": tnf,
            "type": type_bytes,
            "id": record_id,
            "payload": payload,
        })
        if me:
            break
    return records


def _w3_probe_decode_opentag3d(payload: bytes) -> dict[str, Any]:
    # OpenTag3D 2.003 addresses are relative to the MIME payload.
    if len(payload) < 0xA6:
        return {
            "protocol": "OpenTag3D",
            "payload_bytes": len(payload),
            "warning": "payload_too_short_for_core_fields",
        }
    version_raw = int.from_bytes(payload[0x00:0x02], "big")
    rgba = payload[0x3C:0x40]
    material = _w3_probe_clean_ascii(payload[0x02:0x07])
    modifier = _w3_probe_clean_ascii(payload[0x07:0x0C])
    manufacturer = _w3_probe_clean_ascii(payload[0x0C:0x1C])
    color_name = _w3_probe_clean_ascii(payload[0x1C:0x3C])
    return {
        "protocol": "OpenTag3D",
        "version": f"{version_raw / 1000:.3f}",
        "brand": manufacturer or None,
        "material": material or None,
        "subtype": modifier or None,
        "color_name": color_name or None,
        "color_hex": f"#{rgba[0]:02X}{rgba[1]:02X}{rgba[2]:02X}",
        "color_rgba": rgba.hex().upper(),
        "diameter_mm": int.from_bytes(payload[0x8C:0x8E], "big") / 1000.0,
        "nozzle_target_c": payload[0x90] * 5,
        "nozzle_min_c": payload[0x91] * 5,
        "nozzle_max_c": payload[0x92] * 5,
        "bed_target_c": payload[0x94] * 5,
        "bed_min_c": payload[0x95] * 5,
        "bed_max_c": payload[0x96] * 5,
        "dry_temp_c": payload[0x9A] * 5,
        "dry_time_h": payload[0x9B],
        "density_g_cm3": int.from_bytes(payload[0x9C:0x9E], "big") / 1000.0,
        "nominal_weight_g": int.from_bytes(payload[0x9E:0xA0], "big"),
        "empty_spool_weight_g": int.from_bytes(payload[0xA0:0xA2], "big"),
        "measured_length_m": int.from_bytes(payload[0xA2:0xA4], "big"),
        "measured_weight_g": int.from_bytes(payload[0xA4:0xA6], "big"),
        "payload_bytes": len(payload),
    }


def _w3_probe_decode_openspool(payload: bytes) -> dict[str, Any] | None:
    try:
        obj = json.loads(payload.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        return None
    if not isinstance(obj, dict):
        return None
    if str(obj.get("protocol") or "").strip().lower() != "openspool":
        return None

    color = str(obj.get("color_hex") or "").strip().upper().lstrip("#")

    # Le format de base est volontairement minimal. Plusieurs implementations
    # utilisent aussi le profil etendu (weight, empty_weight, diameter, etc.).
    # On accepte ces champs lorsqu'ils existent sans les rendre obligatoires.
    nominal = _w3_number(
        obj.get("weight", obj.get("nominal_weight_g")),
        0.0,
    )
    empty = _w3_number(
        obj.get(
            "empty_weight",
            obj.get("empty_spool_weight", obj.get("core_weight_g")),
        ),
        0.0,
    )
    diameter = _w3_number(obj.get("diameter"), 0.0)

    return {
        "protocol": "OpenSpool",
        "version": obj.get("version"),
        "brand": obj.get("brand"),
        "material": obj.get("type"),
        "subtype": obj.get("subtype") or obj.get("modifier"),
        "color_name": obj.get("color_name"),
        "color_hex": (f"#{color[:6]}" if len(color) >= 6 else None),
        "nominal_weight_g": int(round(nominal)) if nominal > 0 else None,
        "empty_spool_weight_g": int(round(empty)) if empty > 0 else None,
        "diameter_mm": diameter if diameter > 0 else None,
        "min_temp_c": obj.get("min_temp"),
        "max_temp_c": obj.get("max_temp"),
        "bed_min_c": obj.get("bed_min_temp"),
        "bed_max_c": obj.get("bed_max_temp"),
        "raw": obj,
    }


def _w3_probe_decode_tigertag(user_data: bytes) -> dict[str, Any] | None:
    if len(user_data) < 80:
        return None
    magic = int.from_bytes(user_data[0:4], "big")
    name = W3_TIGERTAG_MAGIC.get(magic)
    if not name:
        return None

    product_id = int.from_bytes(user_data[4:8], "big")
    material_id = int.from_bytes(user_data[8:10], "big")
    aspect1_id = user_data[10]
    aspect2_id = user_data[11]
    type_id = user_data[12]
    diameter_id = user_data[13]
    brand_id = int.from_bytes(user_data[14:16], "big")
    rgba = user_data[16:20]
    measure = int.from_bytes(user_data[20:23], "big")
    unit_id = user_data[23]
    remaining = int.from_bytes(user_data[76:79], "big")

    material = W3_TIGERTAG_MATERIAL_SEED.get(material_id)
    aspect1 = W3_TIGERTAG_ASPECT_SEED.get(aspect1_id)
    aspect2 = W3_TIGERTAG_ASPECT_SEED.get(aspect2_id)
    brand = W3_TIGERTAG_BRAND_SEED.get(brand_id)
    unit = W3_TIGERTAG_UNIT_SEED.get(unit_id)

    # La valeur brute reste toujours disponible. On ne convertit vers des
    # grammes que lorsque l'unite est explicitement le gramme : pas de
    # supposition silencieuse pour les autres unites du registre TigerTag.
    nominal_g = measure if unit_id == 0x15 and measure > 0 else None
    remaining_g = remaining if unit_id == 0x15 and remaining > 0 else None

    return {
        "protocol": name,
        "protocol_id": f"0x{magic:08X}",
        "product_id": product_id,
        "material_id": material_id,
        "material": material,
        "aspect1_id": aspect1_id,
        "aspect1": aspect1,
        "aspect2_id": aspect2_id,
        "aspect2": aspect2,
        "subtype": aspect1 or aspect2,
        "type_id": type_id,
        "material_type": W3_TIGERTAG_TYPE_SEED.get(type_id),
        "diameter_id": diameter_id,
        "diameter_mm": W3_TIGERTAG_DIAMETER_SEED.get(diameter_id),
        "brand_id": brand_id,
        "brand": brand,
        "color_hex": f"#{rgba[0]:02X}{rgba[1]:02X}{rgba[2]:02X}",
        "color_rgba": rgba.hex().upper(),
        "measure": measure,
        "measure_unit_id": unit_id,
        "measure_unit": unit,
        "nominal_weight_g": nominal_g,
        "remaining_measure": remaining,
        "remaining_g": remaining_g,
        "nozzle_min_c": int.from_bytes(user_data[24:26], "big"),
        "nozzle_max_c": int.from_bytes(user_data[26:28], "big"),
        "dry_temp_c": user_data[28],
        "dry_time_h": user_data[29],
        "bed_min_c": user_data[30],
        "bed_max_c": user_data[31],
        "registry_resolution": (
            "seed" if brand is not None and material is not None else "partial"
        ),
    }


def _w3_probe_type2_is_blank(user_data: bytes) -> bool:
    """True uniquement pour une zone Type2 réellement vide.

    Accepte :
    - mémoire utilisateur entièrement à 0x00 ;
    - TLV NULL (0x00) ;
    - TLV NDEF de longueur 0 ;
    - terminateur TLV 0xFE suivi uniquement de 0x00.

    Toute autre donnée est considérée comme non vide.
    """
    if not user_data:
        return False

    pos = 0
    saw_empty_ndef = False

    while pos < len(user_data):
        tlv_type = user_data[pos]
        pos += 1

        if tlv_type == 0x00:
            continue

        if tlv_type == 0xFE:
            return all(b == 0x00 for b in user_data[pos:])

        if tlv_type != 0x03:
            return False

        if saw_empty_ndef or pos >= len(user_data):
            return False

        first_len = user_data[pos]
        pos += 1

        if first_len == 0xFF:
            if pos + 2 > len(user_data):
                return False
            tlv_len = int.from_bytes(user_data[pos:pos + 2], "big")
            pos += 2
        else:
            tlv_len = first_len

        if tlv_len != 0:
            return False

        saw_empty_ndef = True

    return True


def _w3_probe_decode_type2(user_data: bytes) -> dict[str, Any]:
    tiger = _w3_probe_decode_tigertag(user_data)
    if tiger is not None:
        return tiger

    records = _w3_probe_parse_ndef_records(user_data)
    if not records:
        return {
            "protocol": "Type2-unknown",
            "user_bytes_read": len(user_data),
        }

    has_w3 = any(
        r["tnf"] == 0x02 and r["type"] == W3_CUSTOM_MIME
        for r in records
    )
    if has_w3:
        result: dict[str, Any] = {
            "protocol": "Wylyn3D",
            "records": len(records),
        }
        for record in records:
            if record["tnf"] == 0x02 and record["type"] == W3_CUSTOM_MIME:
                try:
                    metadata = json.loads(record["payload"].decode("utf-8"))
                except (UnicodeDecodeError, json.JSONDecodeError):
                    metadata = None
                if isinstance(metadata, dict):
                    result.update({
                        "brand": metadata.get("brand"),
                        "material": metadata.get("type"),
                        "color_name": metadata.get("color"),
                        "color_hex": metadata.get("hex"),
                        "remaining_g": metadata.get("remaining_g"),
                        "core_weight_g": metadata.get("core_weight_g"),
                        "bambuddy_id": metadata.get("bambuddy_id"),
                        "w3_id": metadata.get("w3_id"),
                    })
                break
        return result

    for record in records:
        if record["tnf"] == 0x02 and record["type"] == W3_OPENTAG_MIME:
            return _w3_probe_decode_opentag3d(record["payload"])

    for record in records:
        if record["tnf"] == 0x02 and record["type"] == b"application/json":
            decoded = _w3_probe_decode_openspool(record["payload"])
            if decoded is not None:
                return decoded

    return {
        "protocol": "NDEF-unknown",
        "records": [
            {
                "tnf": r["tnf"],
                "type": r["type"].decode("ascii", errors="replace"),
                "payload_bytes": len(r["payload"]),
            }
            for r in records
        ],
    }


def _w3_probe_block(blocks: dict[str, str], number: int) -> bytes:
    raw = blocks.get(str(number))
    if raw is None:
        raise HTTPException(
            status_code=400,
            detail=f"Bloc MIFARE {number} absent.",
        )
    try:
        data = bytes.fromhex("".join(str(raw).split()))
    except ValueError as exc:
        raise HTTPException(
            status_code=400,
            detail=f"Bloc MIFARE {number} invalide.",
        ) from exc
    if len(data) != 16:
        raise HTTPException(
            status_code=400,
            detail=f"Bloc MIFARE {number}: 16 octets requis.",
        )
    return data


def _w3_probe_decode_bambu(blocks: dict[str, str]) -> dict[str, Any]:
    b1 = _w3_probe_block(blocks, 1)
    b2 = _w3_probe_block(blocks, 2)
    b4 = _w3_probe_block(blocks, 4)
    b5 = _w3_probe_block(blocks, 5)
    b6 = _w3_probe_block(blocks, 6)

    material = _w3_probe_clean_ascii(b2)
    detailed = _w3_probe_clean_ascii(b4)
    subtype = detailed
    if material and detailed.lower().startswith(material.lower()):
        subtype = detailed[len(material):].strip(" -_/+")

    rgba = b5[0:4]
    try:
        diameter = struct.unpack("<d", b5[8:16])[0]
        if not (0.5 <= diameter <= 5.0):
            diameter = None
    except struct.error:
        diameter = None

    return {
        "protocol": "Bambu Lab",
        "brand": "Bambu Lab",
        "material": material or None,
        "subtype": subtype or None,
        "detailed_material": detailed or None,
        "material_variant_id": _w3_probe_clean_ascii(b1[0:8]) or None,
        "material_id": _w3_probe_clean_ascii(b1[8:16]) or None,
        "color_hex": f"#{rgba[0]:02X}{rgba[1]:02X}{rgba[2]:02X}",
        "color_rgba": rgba.hex().upper(),
        "nominal_weight_g": int.from_bytes(b5[4:6], "little"),
        "diameter_mm": diameter,
        "dry_temp_c": int.from_bytes(b6[0:2], "little"),
        "dry_time_h": int.from_bytes(b6[2:4], "little"),
        "bed_temp_c": int.from_bytes(b6[6:8], "little"),
        "nozzle_max_c": int.from_bytes(b6[8:10], "little"),
        "nozzle_min_c": int.from_bytes(b6[10:12], "little"),
    }


@app.post("/api/station/nfc/probe")
async def w3_nfc_universal_probe(
    payload: W3NfcUniversalProbeInput,
) -> dict[str, Any]:
    uid = normalize_uid(payload.uid)
    technology = str(payload.technology or "").strip().lower()

    if technology == "type2":
        if not payload.user_data_hex:
            raise HTTPException(status_code=400, detail="user_data_hex requis.")
        try:
            user_data = bytes.fromhex(
                "".join(str(payload.user_data_hex).split())
            )
        except ValueError as exc:
            raise HTTPException(status_code=400, detail="user_data_hex invalide.") from exc
        decoded = _w3_probe_decode_type2(user_data)
    elif technology == "mifare_classic_1k":
        if not payload.mifare_blocks:
            raise HTTPException(status_code=400, detail="mifare_blocks requis.")
        decoded = _w3_probe_decode_bambu(payload.mifare_blocks)
    else:
        decoded = {
            "protocol": "ISO14443A-unknown",
            "technology": payload.technology,
        }

    prefill = await _w3_probe_catalog_prefill(decoded)
    protocol_name = str(decoded.get("protocol") or "").strip()
    external_candidate = (
        protocol_name == "Bambu Lab"
        or protocol_name == "OpenSpool"
        or protocol_name == "OpenTag3D"
        or protocol_name.startswith("TigerTag")
    )

    if technology == "type2":
        if _w3_probe_type2_is_blank(user_data):
            content_state = "blank"
        elif protocol_name == "Wylyn3D":
            content_state = "wylyn3d"
        elif (
            protocol_name == "OpenSpool"
            or protocol_name == "OpenTag3D"
            or protocol_name.startswith("TigerTag")
        ):
            content_state = "external_known"
        elif protocol_name == "NDEF-unknown":
            content_state = "ndef_unknown"
        else:
            content_state = "binary_unknown"
    elif protocol_name == "Bambu Lab":
        content_state = "external_known"
    else:
        content_state = "unknown"

    safe_to_overwrite = (
        technology == "type2"
        and str(payload.tag_kind or "").strip().upper() == "NTAG215"
        and content_state == "blank"
    )

    return {
        "read_only": True,
        "external_candidate": external_candidate,
        "content_state": content_state,
        "safe_to_overwrite": safe_to_overwrite,
        "side": payload.side,
        "uid": uid,
        "technology": payload.technology,
        "tag_kind": payload.tag_kind,
        "sel_res": payload.sel_res,
        "decoded": decoded,
        "prefill": prefill,
        "prefill_ready": bool(prefill.get("ready")),
        "prefill_protocol": prefill.get("protocol"),
        "prefill_brand": prefill.get("brand"),
        "prefill_material": prefill.get("material"),
        "prefill_subtype": prefill.get("subtype"),
        "prefill_color_name": prefill.get("color_name"),
        "prefill_color_hex": prefill.get("color_hex"),
        "prefill_nominal_weight_g": prefill.get("nominal_weight_g"),
        "prefill_core_weight_g": prefill.get("core_weight_hint_g"),
    }


# W3_WEB_AUTH_PHASE5A: authentification du navigateur en mode observation.
# L'obligation de connexion sur les API metier sera activee seulement en phase 5B.
from w3_web_auth import install_web_auth as _w3_install_web_auth
_w3_install_web_auth(app, CONFIG_PATH, DB_PATH)

# Phase 5B : garde Web optionnel (activation explicite apres connexion HTTPS).
from w3_web_guard import install_web_guard as _w3_install_web_guard
_w3_install_web_guard(app, CONFIG_PATH, DB_PATH, _w3_station_authenticated)

# Phase 5D-A: short-code, admin-approved station enrollment. Existing station
# and NFC flows remain unchanged until the corresponding firmware is deployed.
from w3_station_pairing import install_pairing as _w3_install_pairing
_w3_install_pairing(app, CONFIG_PATH, DB_PATH)


# W3_AUTH_PHASE5C: bilan des autorisations du jeton station (sans secrets).
@app.get("/api/auth/station/scope-report", include_in_schema=False)
async def _w3_station_scope_report(request: _W3AuthRequest):
    if not _w3_station_authenticated(request.headers.get("authorization", "")):
        raise HTTPException(status_code=401, detail="Jeton station refuse")
    from w3_station_scope import audit_station_routes, scope_enforced
    result = audit_station_routes(_w3_auth_route_counts)
    return {
        "mode": "enforced" if scope_enforced(CONFIG_PATH) else "observation",
        **result,
    }


# W3 DESTINATIONS BAMBUDDY (inventaire uniquement)
from w3_spool_destinations import install_destinations as _w3_install_destinations
_w3_install_destinations(app, bambuddy_get, bambuddy_request)
