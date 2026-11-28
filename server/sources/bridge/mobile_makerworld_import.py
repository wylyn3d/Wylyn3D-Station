from __future__ import annotations

from typing import Any

import httpx
from fastapi import APIRouter, HTTPException
from pydantic import BaseModel, Field


class MobileMakerWorldImportInput(BaseModel):
    model_id: int = Field(gt=0)

    profile_id: int | None = Field(
        default=None,
        gt=0,
    )

    folder_id: int | None = Field(
        default=None,
        gt=0,
    )


def build_mobile_makerworld_import_router(
    *,
    bambuddy_url: str,
    bambuddy_key: str,
) -> APIRouter:
    router = APIRouter()

    @router.post("/api/mobile/makerworld/import")
    async def import_makerworld_file(
        payload: MobileMakerWorldImportInput,
    ) -> Any:
        request_payload: dict[str, Any] = {
            "model_id": payload.model_id,
        }

        if payload.profile_id is not None:
            request_payload["profile_id"] = (
                payload.profile_id
            )

        if payload.folder_id is not None:
            request_payload["folder_id"] = (
                payload.folder_id
            )

        headers = {
            "X-API-Key": bambuddy_key,
            "Accept": "application/json",
            "Content-Type": "application/json",
        }

        timeout = httpx.Timeout(
            120.0,
            connect=8.0,
        )

        try:
            async with httpx.AsyncClient(
                timeout=timeout,
            ) as client:
                response = await client.post(
                    (
                        f"{bambuddy_url.rstrip('/')}"
                        "/api/v1/makerworld/import"
                    ),
                    headers=headers,
                    json=request_payload,
                )
        except httpx.RequestError as exc:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Impossible de joindre Bambuddy "
                    f"pour l'import MakerWorld : {exc}"
                ),
            ) from exc

        if response.status_code >= 400:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy a refusé l'import : "
                    f"HTTP {response.status_code} — "
                    f"{response.text[:500]}"
                ),
            )

        if not response.content:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy a terminé l'import "
                    "sans retourner de résultat."
                ),
            )

        try:
            return response.json()
        except ValueError as exc:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy a retourné une réponse "
                    "qui n'est pas du JSON valide."
                ),
            ) from exc

    return router