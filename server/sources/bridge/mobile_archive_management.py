"""Safe archive cleanup for Wylyn3D.

Archive deletion is deliberately conservative:
- no active queue reference;
- no print that has started;
- no execution history;
- Bambuddy soft deletion only (purge_stats=false).
"""

# WYLYN3D_ARCHIVE_CLEANUP_MANAGER_V1

from __future__ import annotations

import json
import os
import re
import urllib.error
import urllib.parse
import urllib.request
from collections import defaultdict
from datetime import datetime
from pathlib import Path
from typing import Any

from fastapi import APIRouter, HTTPException


router = APIRouter()

ACTIVE_QUEUE_STATES = {
    "pending",
    "printing",
    "running",
    "paused",
    "pausing",
    "starting",
    "processing",
    "preparing",
}
STARTED_QUEUE_STATES = {
    "completed",
    "failed",
    "stopped",
    "printing",
    "running",
    "paused",
    "pausing",
}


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


def _error_detail(raw: bytes, fallback: str) -> str:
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


def _bambuddy_request(path: str, *, method: str = "GET") -> Any:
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
        with urllib.request.urlopen(request, timeout=12) as response:
            raw = response.read()
    except urllib.error.HTTPError as exc:
        raw = exc.read()
        raise HTTPException(
            status_code=exc.code,
            detail=_error_detail(raw, "Opération refusée par Bambuddy."),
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


def _items(payload: Any, keys: tuple[str, ...]) -> list[dict[str, Any]]:
    if isinstance(payload, list):
        return [item for item in payload if isinstance(item, dict)]
    if isinstance(payload, dict):
        for key in keys:
            value = payload.get(key)
            if isinstance(value, list):
                return [item for item in value if isinstance(item, dict)]
    return []


def _integer(value: Any) -> int:
    try:
        return int(value or 0)
    except (TypeError, ValueError):
        return 0


def _number(value: Any, digits: int = 2) -> float:
    try:
        return round(float(value or 0.0), digits)
    except (TypeError, ValueError):
        return 0.0


def _text(value: Any) -> str:
    return str(value or "").strip()


def _status(value: Any) -> str:
    return _text(value).casefold()


def _name(archive: dict[str, Any]) -> str:
    return (
        _text(archive.get("print_name"))
        or _text(archive.get("filename"))
        or f"Archive #{_integer(archive.get('id')) or '?'}"
    )


def _name_key(value: str) -> str:
    normalized = value.casefold()
    normalized = re.sub(r"\.gcode\.3mf$|\.3mf$", "", normalized)
    return re.sub(r"\s+", " ", normalized).strip()


def _probable_signature(archive: dict[str, Any]) -> tuple[Any, ...]:
    return (
        _name_key(_name(archive)),
        _integer(archive.get("print_time_seconds")),
        _number(archive.get("filament_used_grams"), 2),
        _integer(archive.get("file_size")),
        _integer(archive.get("object_count")),
        _text(archive.get("bed_type")).casefold(),
        _text(archive.get("filament_type")).casefold(),
        _text(archive.get("sliced_for_model")).casefold(),
        _number(archive.get("layer_height"), 3),
        _number(archive.get("nozzle_diameter"), 2),
    )


def _iso_timestamp(value: Any) -> float:
    text = _text(value)
    if not text:
        return 0.0
    try:
        return datetime.fromisoformat(text.replace("Z", "+00:00")).timestamp()
    except (TypeError, ValueError):
        return 0.0


def _queue_references(
    queue_items: list[dict[str, Any]],
) -> dict[int, list[dict[str, Any]]]:
    references: dict[int, list[dict[str, Any]]] = defaultdict(list)
    for item in queue_items:
        archive_id = _integer(item.get("archive_id"))
        if archive_id <= 0:
            continue
        references[archive_id].append(
            {
                "id": _integer(item.get("id")),
                "status": _status(item.get("status")),
                "position": item.get("position"),
                "started_at": item.get("started_at"),
                "completed_at": item.get("completed_at"),
            }
        )
    return references


def _protection_reasons(
    archive: dict[str, Any],
    references: list[dict[str, Any]],
) -> list[str]:
    reasons: list[str] = []

    active = [
        ref for ref in references
        if _status(ref.get("status")) in ACTIVE_QUEUE_STATES
    ]
    if active:
        reasons.append("référencée par la file Bambuddy")

    queue_started = any(
        bool(ref.get("started_at"))
        or _status(ref.get("status")) in STARTED_QUEUE_STATES
        for ref in references
    )
    archive_started = bool(archive.get("started_at"))
    archive_completed = _status(archive.get("status")) in {
        "completed",
        "failed",
        "stopped",
    }
    if queue_started or archive_started or archive_completed:
        reasons.append("une impression a déjà commencé")

    successful_runs = _integer(archive.get("successful_run_count"))
    run_count = _integer(archive.get("run_count"))
    if successful_runs > 0 or run_count > 0:
        reasons.append("historique d’exécution présent")

    return list(dict.fromkeys(reasons))


def _archive_view(
    archive: dict[str, Any],
    references: list[dict[str, Any]],
) -> dict[str, Any]:
    reasons = _protection_reasons(archive, references)
    return {
        "id": _integer(archive.get("id")),
        "name": _name(archive),
        "filename": archive.get("filename"),
        "content_hash": _text(archive.get("content_hash")),
        "created_at": archive.get("created_at"),
        "completed_at": archive.get("completed_at"),
        "status": archive.get("status"),
        "print_time_seconds": archive.get("print_time_seconds"),
        "filament_used_grams": archive.get("filament_used_grams"),
        "filament_type": archive.get("filament_type"),
        "bed_type": archive.get("bed_type"),
        "file_size": archive.get("file_size"),
        "run_count": _integer(archive.get("run_count")),
        "successful_run_count": _integer(
            archive.get("successful_run_count")
        ),
        "failed_run_count": _integer(archive.get("failed_run_count")),
        "is_favorite": bool(archive.get("is_favorite")),
        "original_archive_id": archive.get("original_archive_id"),
        "duplicate_sequence": archive.get("duplicate_sequence"),
        "queue_references": references,
        "protection_reasons": reasons,
        "can_delete": not reasons,
    }


def _keeper_score(item: dict[str, Any]) -> tuple[Any, ...]:
    references = item.get("queue_references") or []
    started_reference = any(ref.get("started_at") for ref in references)
    active_reference = any(
        _status(ref.get("status")) in ACTIVE_QUEUE_STATES
        for ref in references
    )
    return (
        bool(item.get("protection_reasons")),
        _integer(item.get("successful_run_count")),
        _integer(item.get("run_count")),
        started_reference,
        active_reference,
        bool(item.get("is_favorite")),
        item.get("original_archive_id") is None,
        -_integer(item.get("id")),
    )


def _groups(
    archives: list[dict[str, Any]],
    references: dict[int, list[dict[str, Any]]],
) -> list[dict[str, Any]]:
    views = {
        _integer(archive.get("id")): _archive_view(
            archive,
            references.get(_integer(archive.get("id")), []),
        )
        for archive in archives
        if _integer(archive.get("id")) > 0
    }
    assigned: set[int] = set()
    groups: list[dict[str, Any]] = []

    exact: dict[str, list[int]] = defaultdict(list)
    for archive_id, view in views.items():
        content_hash = _text(view.get("content_hash"))
        if content_hash:
            exact[content_hash].append(archive_id)

    for content_hash, ids in exact.items():
        if len(ids) < 2:
            continue
        assigned.update(ids)
        group_items = [views[archive_id] for archive_id in ids]
        keeper = max(group_items, key=_keeper_score)
        groups.append(
            {
                "id": f"exact:{content_hash}",
                "kind": "exact",
                "label": "Copies strictement identiques",
                "name": keeper["name"],
                "recommended_keeper_id": keeper["id"],
                "items": sorted(
                    group_items,
                    key=lambda item: (
                        -_iso_timestamp(item.get("created_at")),
                        -_integer(item.get("id")),
                    ),
                ),
            }
        )

    probable: dict[tuple[Any, ...], list[int]] = defaultdict(list)
    archive_by_id = {
        _integer(archive.get("id")): archive
        for archive in archives
        if _integer(archive.get("id")) > 0
    }
    for archive_id, archive in archive_by_id.items():
        if archive_id in assigned:
            continue
        probable[_probable_signature(archive)].append(archive_id)

    for signature, ids in probable.items():
        if len(ids) < 2:
            continue
        group_items = [views[archive_id] for archive_id in ids]
        keeper = max(group_items, key=_keeper_score)
        groups.append(
            {
                "id": "probable:" + ":".join(str(part) for part in signature),
                "kind": "probable",
                "label": "Doublons techniques probables",
                "name": keeper["name"],
                "recommended_keeper_id": keeper["id"],
                "items": sorted(
                    group_items,
                    key=lambda item: (
                        -_iso_timestamp(item.get("created_at")),
                        -_integer(item.get("id")),
                    ),
                ),
            }
        )

    groups.sort(
        key=lambda group: max(
            (_integer(item.get("id")) for item in group["items"]),
            default=0,
        ),
        reverse=True,
    )
    return groups


def _snapshot() -> tuple[
    list[dict[str, Any]],
    list[dict[str, Any]],
    dict[int, list[dict[str, Any]]],
]:
    archives = _items(
        _bambuddy_request("/api/v1/archives/"),
        ("items", "archives", "results", "data"),
    )
    queue_items = _items(
        _bambuddy_request("/api/v1/queue/"),
        ("items", "queue", "results", "data"),
    )
    return archives, queue_items, _queue_references(queue_items)


@router.get("/api/mobile/archive-manager")
def archive_manager_list() -> dict[str, Any]:
    archives, queue_items, references = _snapshot()
    groups = _groups(archives, references)
    duplicate_items = sum(max(len(group["items"]) - 1, 0) for group in groups)
    deletable_items = sum(
        1
        for group in groups
        for item in group["items"]
        if item.get("can_delete")
        and item.get("id") != group.get("recommended_keeper_id")
    )
    return {
        "ok": True,
        "policy": {
            "delete_mode": "soft-delete",
            "purge_stats": False,
            "automatic_delete": False,
            "printed_archives_protected": True,
            "queue_references_protected": True,
        },
        "summary": {
            "archives": len(archives),
            "queue_items": len(queue_items),
            "groups": len(groups),
            "duplicate_items": duplicate_items,
            "deletable_items": deletable_items,
        },
        "groups": groups,
    }


def _find_archive(
    archive_id: int,
    archives: list[dict[str, Any]],
) -> dict[str, Any]:
    for archive in archives:
        if _integer(archive.get("id")) == archive_id:
            return archive
    raise HTTPException(status_code=404, detail="Archive introuvable.")


@router.get("/api/mobile/archive-manager/{archive_id}/impact")
def archive_delete_impact(archive_id: int) -> dict[str, Any]:
    archives, _, references = _snapshot()
    archive = _find_archive(archive_id, archives)
    view = _archive_view(archive, references.get(archive_id, []))
    upstream = _bambuddy_request(
        f"/api/v1/archives/{archive_id}/delete-impact"
    )
    return {
        "ok": True,
        "archive": view,
        "can_delete": view["can_delete"],
        "protection_reasons": view["protection_reasons"],
        "delete_mode": "soft-delete",
        "purge_stats": False,
        "bambuddy_impact": upstream,
    }


@router.delete("/api/mobile/archive-manager/{archive_id}")
def archive_soft_delete(archive_id: int) -> dict[str, Any]:
    archives, _, references = _snapshot()
    archive = _find_archive(archive_id, archives)
    view = _archive_view(archive, references.get(archive_id, []))

    if not view["can_delete"]:
        reasons = ", ".join(view["protection_reasons"])
        raise HTTPException(
            status_code=409,
            detail=f"Suppression protégée : {reasons}.",
        )

    # Relecture de l'impact immédiatement avant la suppression.
    _bambuddy_request(f"/api/v1/archives/{archive_id}/delete-impact")
    result = _bambuddy_request(
        "/api/v1/archives/"
        + urllib.parse.quote(str(archive_id), safe="")
        + "?purge_stats=false",
        method="DELETE",
    )
    return {
        "ok": True,
        "archive_id": archive_id,
        "name": view["name"],
        "deleted": True,
        "delete_mode": "soft-delete",
        "purge_stats": False,
        "bambuddy": result,
    }
