"""Wylyn3D P1S chamber-light bridge.

This module intentionally delegates the command to Bambuddy's authenticated
printer-control API.  It never opens a second MQTT connection to the printer.
"""

# WYLYN3D_P1S_LIGHT_CONTROL_V1
# WYLYN3D_P1S_LIGHT_CONFIG_FIX_V1

from __future__ import annotations

import json
import os
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

from fastapi import APIRouter, HTTPException
from pydantic import BaseModel


router = APIRouter()


class ChamberLightRequest(BaseModel):
    on: bool


def _configuration() -> tuple[str, str]:
    config: dict[str, Any] = {}

    candidates = []
    configured_path = (
        os.getenv("WYLYN3D_CONFIG_PATH", "").strip()
        or os.getenv("WYLYN_CONFIG", "").strip()
    )
    if configured_path:
        candidates.append(Path(configured_path))

    candidates.extend(
        [
            Path("/config/config.json"),
            Path("/app/config.json"),
            Path(__file__).resolve().parent / "config.json",
            Path("config.json"),
        ]
    )

    for path in candidates:
        try:
            if path.is_file():
                config = json.loads(path.read_text(encoding="utf-8"))
                break
        except (OSError, ValueError, TypeError):
            continue

    base_url = (
        os.getenv("BAMBUDDY_URL", "").strip()
        or str(config.get("bambuddy_url") or "").strip()
    ).rstrip("/")

    api_key = (
        os.getenv("BAMBUDDY_API_KEY", "").strip()
        or str(config.get("api_key") or "").strip()
    )

    if not base_url:
        raise HTTPException(
            status_code=503,
            detail="URL Bambuddy absente de la configuration Wylyn3D.",
        )

    if not api_key:
        raise HTTPException(
            status_code=503,
            detail="Clé API Bambuddy absente de la configuration Wylyn3D.",
        )

    return base_url, api_key


def _bambuddy_request(
    path: str,
    *,
    method: str = "GET",
) -> dict[str, Any]:
    base_url, api_key = _configuration()
    request = urllib.request.Request(
        base_url + path,
        method=method,
        headers={
            "Accept": "application/json",
            "X-API-Key": api_key,
        },
    )

    try:
        with urllib.request.urlopen(request, timeout=8) as response:
            raw = response.read()
    except urllib.error.HTTPError as exc:
        raw = exc.read()
        detail = "Commande refusée par Bambuddy."
        try:
            payload = json.loads(raw.decode("utf-8"))
            detail = str(payload.get("detail") or payload.get("message") or detail)
        except (ValueError, UnicodeDecodeError, AttributeError):
            pass
        raise HTTPException(status_code=exc.code, detail=detail) from exc
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        raise HTTPException(
            status_code=503,
            detail=f"Bambuddy injoignable : {exc}",
        ) from exc

    if not raw:
        return {}

    try:
        payload = json.loads(raw.decode("utf-8"))
    except (ValueError, UnicodeDecodeError) as exc:
        raise HTTPException(
            status_code=502,
            detail="Réponse Bambuddy illisible.",
        ) from exc

    return payload if isinstance(payload, dict) else {"result": payload}


def _read_light(printer_id: int) -> dict[str, Any]:
    status = _bambuddy_request(f"/api/v1/printers/{printer_id}/status")
    raw_light = status.get("chamber_light")

    return {
        "ok": True,
        "printer_id": printer_id,
        "connected": status.get("connected") is True,
        "on": raw_light if isinstance(raw_light, bool) else None,
        "state": status.get("state"),
    }


@router.get("/api/mobile/printer/{printer_id}/light")
def get_printer_light(printer_id: int) -> dict[str, Any]:
    return _read_light(printer_id)


@router.post("/api/mobile/printer/{printer_id}/light")
def set_printer_light(
    printer_id: int,
    request: ChamberLightRequest,
) -> dict[str, Any]:
    wanted = bool(request.on)
    query = urllib.parse.urlencode(
        {"on": "true" if wanted else "false"}
    )

    _bambuddy_request(
        f"/api/v1/printers/{printer_id}/chamber-light?{query}",
        method="POST",
    )

    deadline = time.monotonic() + 4.0
    last_state: dict[str, Any] | None = None

    while time.monotonic() < deadline:
        time.sleep(0.25)
        last_state = _read_light(printer_id)
        if last_state.get("on") is wanted:
            return {
                **last_state,
                "confirmed": True,
            }

    return {
        **(last_state or {"printer_id": printer_id, "on": wanted}),
        "ok": True,
        "confirmed": False,
        "detail": "Commande acceptée ; confirmation d’état encore en attente.",
    }
