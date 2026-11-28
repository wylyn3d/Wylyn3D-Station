"""Safe Bambuddy queue-management proxy for Wylyn3D.

Only pending queue items may be reordered or deleted through this module.
Starting a print deliberately remains handled by Wylyn3D pre-flight V6.
"""

# WYLYN3D_BAMBUDDY_QUEUE_MANAGER_V1

from __future__ import annotations

import json
import os
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any

from fastapi import APIRouter, HTTPException
from pydantic import BaseModel, Field


router = APIRouter()


class QueuePositionRequest(BaseModel):
    position: int = Field(ge=1)


def _configuration() -> tuple[str, str]:
    config: dict[str, Any] = {}
    candidates: list[Path] = []

    for variable in ("WYLYN_CONFIG", "WYLYN3D_CONFIG_PATH"):
        configured = os.getenv(variable, "").strip()
        if configured:
            candidates.append(Path(configured))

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


def _detail(raw: bytes, fallback: str) -> str:
    try:
        payload = json.loads(raw.decode("utf-8"))
    except (ValueError, UnicodeDecodeError):
        return fallback

    if isinstance(payload, dict):
        return str(
            payload.get("detail")
            or payload.get("message")
            or payload.get("error")
            or fallback
        )
    return fallback


def _bambuddy_request(
    path: str,
    *,
    method: str = "GET",
    body: dict[str, Any] | None = None,
) -> Any:
    base_url, api_key = _configuration()
    data = None
    headers = {
        "Accept": "application/json",
        "X-API-Key": api_key,
    }

    if body is not None:
        data = json.dumps(body).encode("utf-8")
        headers["Content-Type"] = "application/json"

    request = urllib.request.Request(
        base_url + path,
        data=data,
        method=method,
        headers=headers,
    )

    try:
        with urllib.request.urlopen(request, timeout=10) as response:
            raw = response.read()
    except urllib.error.HTTPError as exc:
        raw = exc.read()
        raise HTTPException(
            status_code=exc.code,
            detail=_detail(raw, "Opération refusée par Bambuddy."),
        ) from exc
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        raise HTTPException(
            status_code=503,
            detail=f"Bambuddy injoignable : {exc}",
        ) from exc

    if not raw:
        return {}

    try:
        return json.loads(raw.decode("utf-8"))
    except (ValueError, UnicodeDecodeError) as exc:
        raise HTTPException(
            status_code=502,
            detail="Réponse Bambuddy illisible.",
        ) from exc


def _item_payload(payload: Any) -> dict[str, Any]:
    if isinstance(payload, dict):
        if isinstance(payload.get("data"), dict):
            return payload["data"]
        if isinstance(payload.get("item"), dict):
            return payload["item"]
        return payload
    return {}


def _get_item(item_id: int) -> dict[str, Any]:
    item = _item_payload(
        _bambuddy_request(f"/api/v1/queue/{item_id}")
    )
    if not item:
        raise HTTPException(
            status_code=502,
            detail="Élément de file Bambuddy illisible.",
        )
    return item


def _require_pending(item: dict[str, Any]) -> None:
    status = str(item.get("status") or "").strip().lower()
    if status != "pending":
        raise HTTPException(
            status_code=409,
            detail=(
                "Seul un élément encore en attente peut être modifié "
                f"(état actuel : {status or 'inconnu'})."
            ),
        )


@router.get("/api/mobile/queue-manager/info")
def queue_manager_info() -> dict[str, Any]:
    base_url, _ = _configuration()
    public_url = base_url

    for candidate_path in (
        Path("/config/config.json"),
        Path("/app/config.json"),
        Path(__file__).resolve().parent / "config.json",
        Path("config.json"),
    ):
        try:
            if candidate_path.is_file():
                candidate_config = json.loads(
                    candidate_path.read_text(encoding="utf-8")
                )
                candidate_public = str(
                    candidate_config.get("bambuddy_public_url") or ""
                ).strip()
                if candidate_public:
                    public_url = candidate_public.rstrip("/")
                break
        except (OSError, ValueError, TypeError):
            continue

    return {
        "ok": True,
        "bambuddy_url": public_url,
        "policy": "pending-only",
        "automatic_start": False,
    }


@router.patch("/api/mobile/queue-manager/{item_id}/position")
def move_queue_item(
    item_id: int,
    request: QueuePositionRequest,
) -> dict[str, Any]:
    before = _get_item(item_id)
    _require_pending(before)

    _bambuddy_request(
        f"/api/v1/queue/{item_id}",
        method="PATCH",
        body={"position": request.position},
    )
    after = _get_item(item_id)

    return {
        "ok": True,
        "item_id": item_id,
        "previous_position": before.get("position"),
        "position": after.get("position"),
        "item": after,
    }


@router.delete("/api/mobile/queue-manager/{item_id}")
def delete_queue_item(item_id: int) -> dict[str, Any]:
    item = _get_item(item_id)
    _require_pending(item)

    _bambuddy_request(
        f"/api/v1/queue/{item_id}",
        method="DELETE",
    )

    return {
        "ok": True,
        "item_id": item_id,
        "deleted": True,
        "name": (
            item.get("archive_name")
            or item.get("library_file_name")
            or f"Fichier #{item_id}"
        ),
    }
