# WYLYN3D_STATION_SCALE_LIVE_V1 - Telemetrie volatile, sans persistence.
# Ne touche PAS a station_state, Bambuddy, aux NFC ni aux queues offline.
from __future__ import annotations

import math
import os
import time
from datetime import datetime, timezone
from typing import Awaitable, Callable, Any

from fastapi import FastAPI, Header, HTTPException
from pydantic import BaseModel, Field

_TIMEOUT_S = 6.0
_live: dict[str, Any] | None = None
_seen_monotonic = 0.0


class ScaleLiveInput(BaseModel):
    source: str = Field(default="u177", pattern="^u177$")
    weight_g: float | None = Field(default=None, ge=-30, le=6000)
    online: bool = False
    valid: bool = False
    stable: bool = False
    tare_ok: bool = False
    cal_ok: bool = False
    fault: bool = False


def snapshot() -> dict[str, Any]:
    if _live is None:
        return {
            "source": "u177", "status": "no_data", "fresh": False,
            "weight_g": None, "stable": False, "online": False,
            "valid": False, "updated_at": None, "age_s": None,
        }
    age = max(0.0, time.monotonic() - _seen_monotonic)
    if age > _TIMEOUT_S:
        return {
            "source": "u177", "status": "stale", "fresh": False,
            "weight_g": None, "stable": False, "online": False,
            "valid": False, "updated_at": _live["updated_at"],
            "age_s": round(age, 1),
        }
    result = dict(_live)
    result["fresh"] = True
    result["age_s"] = round(age, 1)
    return result


def install(app: FastAPI, broadcast: Callable[[str, Any], Awaitable[None]]) -> None:
    @app.get("/api/station/scale/live")
    async def get_live_scale() -> dict[str, Any]:
        return snapshot()

    @app.post("/api/station/scale/live")
    async def publish_live_scale(
        payload: ScaleLiveInput,
        x_w3_scale_token: str | None = Header(default=None),
    ) -> dict[str, Any]:
        global _live, _seen_monotonic
        # Optionnel. Configurer WYLYN_SCALE_PUSH_TOKEN sur le Bridge et
        # W3_SCALE_PUSH_TOKEN dans le firmware si l'endpoint est expose.
        expected = os.environ.get("WYLYN_SCALE_PUSH_TOKEN", "")
        if expected:
            import hmac
            if not hmac.compare_digest(x_w3_scale_token or "", expected):
                raise HTTPException(status_code=403, detail="Scale token invalide")
        # Pas de propagation de NaN/inf dans la telemetrie.
        if payload.weight_g is not None and not math.isfinite(payload.weight_g):
            raise HTTPException(status_code=422, detail="Poids non fini")
        ready = (
            payload.online and payload.valid and payload.tare_ok
            and payload.cal_ok and not payload.fault
            and payload.weight_g is not None
        )
        data = {
            "source": "u177",
            "weight_g": round(float(payload.weight_g), 2) if ready else None,
            "online": bool(payload.online),
            "valid": bool(ready),
            "stable": bool(ready and payload.stable),
            "status": ("offline" if not payload.online else
                       "not_ready" if not ready else
                       "stable" if payload.stable else "stabilizing"),
            "updated_at": datetime.now(timezone.utc).isoformat(),
        }
        _live = data
        _seen_monotonic = time.monotonic()
        result = snapshot()
        await broadcast("scale_live", result)
        return result
