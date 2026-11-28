from __future__ import annotations

from typing import Any, Literal

import httpx
from starlette.responses import Response, StreamingResponse
from fastapi import (
    APIRouter,
    HTTPException,
    Path,
)
from pydantic import BaseModel, Field


PresetSource = Literal[
    "orca_cloud",
    "cloud",
    "local",
    "standard",
]


class MobilePipelineEligibilityInput(
    BaseModel
):
    source_library_file_id: int = Field(
        gt=0,
    )


class MobilePresetRef(BaseModel):
    source: PresetSource
    id: str = Field(
        min_length=1,
    )


# WYLYN3D_SAFE_PRINT_SETTINGS_BRIDGE_V1
class MobileSafeProcessOverrides(BaseModel):
    enable_support: bool | None = None
    sparse_infill_density: int | None = Field(default=None, ge=0, le=100)
    layer_height: float | None = Field(default=None, ge=0.08, le=0.28)
    brim_type: Literal["no_brim", "auto_brim"] | None = None


class MobilePipelinePrepareInput(
    BaseModel
):
    source_library_file_id: int = Field(
        gt=0,
    )
    plate: int = Field(
        default=1,
        ge=0,
    )
    filament_presets: (
        list[MobilePresetRef] | None
    ) = None
    ams_mapping: list[int] | None = None
    process_overrides: MobileSafeProcessOverrides | None = None



class MobilePreparedQueueInput(
    BaseModel
):
    library_file_id: int = Field(
        gt=0,
    )
    printer_id: int = Field(
        default=1,
        gt=0,
    )
    plate_id: int | None = Field(
        default=None,
        ge=0,
    )
    ams_mapping: list[int] = Field(
        min_length=1,
    )


def build_mobile_pipeline_eligibility_router(
    *,
    bambuddy_url: str,
    bambuddy_key: str,
    configured_printer_id: int,  # W3_P27G_NO_PHANTOM_AMS_20261028
) -> APIRouter:
    router = APIRouter()

    # WYLYN3D_LOCAL_PIPELINE_CORE_V1
    # Configuration locale ; Bambuddy reste le moteur de tranchage.
    local_pipelines: dict[int, dict[str, Any]] = {3: {'name': 'P1S — PLA Basic — 0,20 — PEI texturé', 'description': 'Configuration locale Wylyn3D basée sur le pipeline Bambuddy #3 validé.', 'printer_preset': {'source': 'cloud', 'id': 'PMUSeceb7539b9ab68'}, 'process_preset': {'source': 'cloud', 'id': 'PPUS42fb05ff5cfe51'}, 'filament_presets': [{'source': 'cloud', 'id': 'PFUSc0871ccecd75f1'}], 'bed_type': 'Textured PEI Plate', 'id': 3, 'created_by': None, 'target_kind': 'specific_printer', 'target_printer_id': 1, 'target_model_class': None, 'fanout_strategy': 'max_parallel', 'wylyn3d_local': True}}

    def get_local_pipeline(pipeline_id: int) -> dict[str, Any]:
        pipeline = local_pipelines.get(pipeline_id)
        if pipeline is None:
            raise HTTPException(
                status_code=404,
                detail=f"Configuration Wylyn3D #{pipeline_id} introuvable.",
            )
        return pipeline


    base_url = bambuddy_url.rstrip("/")

    headers = {
        "X-API-Key": bambuddy_key,
        "Accept": "application/json",
        "Content-Type": "application/json",
    }

    async def bambuddy_request(
        *,
        method: str,
        path: str,
        operation: str,
        json_body: dict[str, Any] | None = None,
        timeout_seconds: float = 120.0,
    ) -> Any:
        timeout = httpx.Timeout(
            timeout_seconds,
            connect=10.0,
        )

        try:
            async with httpx.AsyncClient(
                timeout=timeout,
            ) as client:
                response = await client.request(
                    method=method,
                    url=f"{base_url}{path}",
                    headers=headers,
                    json=json_body,
                )
        except httpx.RequestError as exc:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Impossible de joindre Bambuddy "
                    f"pour {operation} : {exc}"
                ),
            ) from exc

        if response.status_code >= 400:
            returned_status = (
                response.status_code
                if response.status_code < 500
                else 502
            )

            raise HTTPException(
                status_code=returned_status,
                detail=(
                    "Bambuddy a refusé "
                    f"{operation} : "
                    f"HTTP {response.status_code} — "
                    f"{response.text[:1200]}"
                ),
            )

        if not response.content:
            return {}

        try:
            return response.json()
        except ValueError as exc:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy a retourné une "
                    "réponse qui n'est pas du "
                    f"JSON valide pendant {operation}."
                ),
            ) from exc

    def unwrap_data(value: Any) -> Any:
        if (
            isinstance(value, dict)
            and isinstance(
                value.get("data"),
                (dict, list),
            )
        ):
            return value["data"]

        return value

    def validate_preset_ref(
        value: Any,
        *,
        label: str,
    ) -> dict[str, str]:
        if not isinstance(value, dict):
            raise HTTPException(
                status_code=422,
                detail=(
                    f"Le {label} du pipeline "
                    "est absent ou invalide."
                ),
            )

        source = value.get("source")
        preset_id = value.get("id")

        if (
            source not in {
                "orca_cloud",
                "cloud",
                "local",
                "standard",
            }
            or not isinstance(
                preset_id,
                str,
            )
            or not preset_id.strip()
        ):
            raise HTTPException(
                status_code=422,
                detail=(
                    f"Le {label} du pipeline "
                    "est incomplet."
                ),
            )

        return {
            "source": source,
            "id": preset_id.strip(),
        }

    @router.get(
        "/api/mobile/filament-presets"
    )
    async def mobile_filament_presets() -> Any:
        raw = await bambuddy_request(
            method="GET",
            path="/api/v1/slicer/presets",
            operation=(
                "lire les profils filament"
            ),
        )

        data = unwrap_data(raw)

        if not isinstance(data, dict):
            raise HTTPException(
                status_code=502,
                detail=(
                    "La liste des profils filament "
                    "a un format inattendu."
                ),
            )

        presets: list[dict[str, Any]] = []
        seen: set[tuple[str, str]] = set()

        for source in (
            "local",
            "orca_cloud",
            "cloud",
            "standard",
        ):
            source_group = data.get(source)

            if not isinstance(
                source_group,
                dict,
            ):
                continue

            items = source_group.get(
                "filament"
            )

            if not isinstance(items, list):
                continue

            for item in items:
                if not isinstance(item, dict):
                    continue

                preset_id = str(
                    item.get("id", "")
                ).strip()

                name = str(
                    item.get("name", "")
                ).strip()

                if not preset_id or not name:
                    continue

                is_personal = (
                    source in {
                        "local",
                        "orca_cloud",
                    }
                    or (
                        source == "cloud"
                        and preset_id.startswith(
                            "PFUS"
                        )
                    )
                )

                if not is_personal:
                    continue

                key = (
                    source,
                    preset_id,
                )

                if key in seen:
                    continue

                seen.add(key)

                presets.append({
                    "source": source,
                    "id": preset_id,
                    "name": name,
                    "filament_type":
                        item.get(
                            "filament_type"
                        ),
                    "filament_colour":
                        item.get(
                            "filament_colour"
                        ),
                    "is_custom": True,
                })

        presets.sort(
            key=lambda item:
                str(
                    item.get("name", "")
                ).casefold()
        )

        return {
            "presets": presets,
            "count": len(presets),
        }

    @router.get(
        "/api/mobile/printer/ams-slots"
    )
    async def mobile_ams_slots(
        printer_id: int | None = None,
    ) -> Any:
        # P27G : ne JAMAIS inventer une P1S #1 si Bridge sans imprimante.
        if configured_printer_id <= 0:
            return {
                "printer": None,
                "slots": [],
                "count": 0,
                "configured": False,
                "reason": "printer_not_configured",
            }
        if printer_id is None:
            printer_id = configured_printer_id
        if printer_id != configured_printer_id:
            raise HTTPException(
                status_code=409,
                detail="Imprimante différente de la configuration du Bridge.",
            )
        if printer_id <= 0:
            raise HTTPException(
                status_code=422,
                detail=(
                    "Identifiant d'imprimante "
                    "invalide."
                ),
            )

        status_raw = await bambuddy_request(
            method="GET",
            path=(
                f"/api/v1/printers/"
                f"{printer_id}/status"
            ),
            operation=(
                "lire l'état de l'AMS"
            ),
        )

        remain_raw = await bambuddy_request(
            method="GET",
            path=(
                f"/api/v1/printers/"
                f"{printer_id}/"
                "inventory-remain"
            ),
            operation=(
                "lire les quantités restantes"
            ),
        )

        preset_raw = await bambuddy_request(
            method="GET",
            path=(
                f"/api/v1/printers/"
                f"{printer_id}/slot-presets"
            ),
            operation=(
                "lire les profils des "
                "emplacements AMS"
            ),
        )

        spools_raw = await bambuddy_request(
            method="GET",
            path="/api/v1/inventory/spools",
            operation=(
                "lire l'inventaire des bobines"
            ),
        )

        status = unwrap_data(status_raw)
        remain = unwrap_data(remain_raw)
        slot_presets = unwrap_data(
            preset_raw
        )
        spools = unwrap_data(spools_raw)

        if not isinstance(status, dict):
            raise HTTPException(
                status_code=502,
                detail=(
                    "L'état de l'imprimante "
                    "a un format inattendu."
                ),
            )

        remaining_map = {}

        if isinstance(remain, dict):
            candidate = remain.get(
                "inventory_remain_g",
                remain,
            )

            if isinstance(candidate, dict):
                remaining_map = candidate

        if not isinstance(
            slot_presets,
            dict,
        ):
            slot_presets = {}

        if not isinstance(spools, list):
            spools = []

        by_uuid: dict[str, dict[str, Any]] = {}
        by_tag: dict[str, dict[str, Any]] = {}

        for spool in spools:
            if not isinstance(spool, dict):
                continue

            tray_uuid = spool.get(
                "tray_uuid"
            )

            tag_uid = spool.get(
                "tag_uid"
            )

            if (
                isinstance(tray_uuid, str)
                and tray_uuid
            ):
                by_uuid[tray_uuid] = spool

            if (
                isinstance(tag_uid, str)
                and tag_uid
            ):
                by_tag[tag_uid] = spool

        slots: list[dict[str, Any]] = []

        ams_units = status.get("ams")

        if not isinstance(ams_units, list):
            ams_units = []

        for ams in ams_units:
            if not isinstance(ams, dict):
                continue

            ams_id = int(
                ams.get("id", 0)
            )

            trays = ams.get("tray")

            if not isinstance(trays, list):
                continue

            for tray in trays:
                if not isinstance(tray, dict):
                    continue

                if not tray.get("exists"):
                    continue

                tray_id = int(
                    tray.get("id", 0)
                )

                global_tray_id = (
                    ams_id * 4 + tray_id
                )

                spool = (
                    by_uuid.get(
                        str(
                            tray.get(
                                "tray_uuid",
                                "",
                            )
                        )
                    )
                    or by_tag.get(
                        str(
                            tray.get(
                                "tag_uid",
                                "",
                            )
                        )
                    )
                    or {}
                )

                preset = slot_presets.get(
                    str(global_tray_id),
                    {},
                )

                remaining = (
                    remaining_map.get(
                        str(global_tray_id)
                    )
                )

                if remaining is None:
                    remaining = (
                        remaining_map.get(
                            global_tray_id
                        )
                    )

                slots.append({
                    "global_tray_id":
                        global_tray_id,
                    "ams_id": ams_id,
                    "tray_id": tray_id,
                    "display_number":
                        global_tray_id + 1,
                    "material":
                        spool.get("material")
                        or tray.get(
                            "tray_type"
                        ),
                    "subtype":
                        spool.get("subtype")
                        or tray.get(
                            "tray_sub_brands"
                        ),
                    "brand":
                        spool.get("brand"),
                    "color_name":
                        spool.get(
                            "color_name"
                        ),
                    "rgba":
                        spool.get("rgba")
                        or tray.get(
                            "tray_color"
                        ),
                    "remaining_g":
                        remaining,
                    "spool_id":
                        spool.get("id"),
                    "tag_uid":
                        tray.get("tag_uid"),
                    "tray_uuid":
                        tray.get(
                            "tray_uuid"
                        ),
                    "tray_info_idx":
                        tray.get(
                            "tray_info_idx"
                        ),
                    "preset_id":
                        (
                            preset.get(
                                "preset_id"
                            )
                            if isinstance(
                                preset,
                                dict,
                            )
                            else None
                        ),
                    "preset_name":
                        (
                            preset.get(
                                "preset_name"
                            )
                            if isinstance(
                                preset,
                                dict,
                            )
                            else None
                        ),
                })

        slots.sort(
            key=lambda item:
                int(
                    item["global_tray_id"]
                )
        )

        return {
            "printer": {
                "id": status.get("id"),
                "name": status.get("name"),
                "connected":
                    status.get("connected"),
                "state": status.get("state"),
                "ams_exists":
                    status.get("ams_exists"),
            },
            "slots": slots,
            "count": len(slots),
        }

    @router.post(
        "/api/mobile/pipelines/"
        "{pipeline_id}/check-eligibility"
    )
    async def check_pipeline_eligibility(
        payload:
            MobilePipelineEligibilityInput,
        pipeline_id: int = Path(gt=0),
    ) -> Any:
        pipeline = get_local_pipeline(
            pipeline_id
        )

        await bambuddy_request(
            method="GET",
            path=(
                "/api/v1/library/files/"
                f"{payload.source_library_file_id}"
            ),
            operation=(
                "vérifier le fichier à préparer"
            ),
        )

        return {
            "ok": True,
            "pipeline_id": pipeline_id,
            "pipeline": pipeline,
            "source_library_file_id":
                payload.source_library_file_id,
            "issues": [],
            "warnings": [],
            "wylyn3d_local_pipeline": True,
        }


    @router.post(
        "/api/mobile/pipelines/"
        "{pipeline_id}/prepare"
    )
    async def prepare_pipeline_file(
        payload:
            MobilePipelinePrepareInput,
        pipeline_id: int = Path(gt=0),
    ) -> Any:
        print(
            "WYLYN3D_PREPARE_TRACE_V1 IN "
            f"pipeline_id={pipeline_id} "
            f"payload={payload!r}",
            flush=True,
        )

        pipeline = get_local_pipeline(
            pipeline_id
        )

        if not isinstance(pipeline, dict):
            raise HTTPException(
                status_code=502,
                detail=(
                    "La configuration de "
                    "préparation a un format "
                    "inattendu."
                ),
            )

        printer_preset = (
            validate_preset_ref(
                pipeline.get(
                    "printer_preset"
                ),
                label=(
                    "profil d'imprimante"
                ),
            )
        )

        process_preset = (
            validate_preset_ref(
                pipeline.get(
                    "process_preset"
                ),
                label=(
                    "profil de procédé"
                ),
            )
        )

        pipeline_filaments = (
            pipeline.get(
                "filament_presets"
            )
        )

        if payload.filament_presets:
            selected_filaments = [
                {
                    "source": item.source,
                    "id": item.id.strip(),
                }
                for item
                in payload.filament_presets
            ]
        else:
            if (
                not isinstance(
                    pipeline_filaments,
                    list,
                )
                or not pipeline_filaments
            ):
                raise HTTPException(
                    status_code=422,
                    detail=(
                        "Le pipeline ne contient "
                        "aucun profil filament."
                    ),
                )

            selected_filaments = [
                validate_preset_ref(
                    item,
                    label=(
                        "profil filament"
                    ),
                )
                for item
                in pipeline_filaments
            ]

        selected_ams_mapping = None

        if payload.ams_mapping is not None:
            if (
                not payload.ams_mapping
                or not all(
                    isinstance(value, int)
                    and value >= 0
                    for value
                    in payload.ams_mapping
                )
            ):
                raise HTTPException(
                    status_code=422,
                    detail=(
                        "La sélection des "
                        "emplacements AMS est "
                        "invalide."
                    ),
                )

            selected_ams_mapping = list(
                payload.ams_mapping
            )

        # WYLYN3D_SINGLE_FILAMENT_NORMALIZE_V1
        #
        # L'interface actuelle propose un seul profil filament
        # principal et une seule bobine physique. Les couches UI
        # historiques peuvent toutefois dupliquer cette sélection
        # pour chaque slot déclaré dans le 3MF (ex. 4 fois le même
        # profil + 4 fois le même slot AMS).
        #
        # Bambuddy 1.2.5.2 bascule alors à tort sur le chemin
        # "embedded settings" malgré use_embedded_settings=False.
        #
        # On ne compacte QUE si profil ET mapping sont tous deux
        # strictement identiques. Un vrai futur multi-matériau avec
        # profils ou slots distincts est donc conservé tel quel.
        if (
            len(selected_filaments) > 1
            and selected_ams_mapping
            and len(selected_ams_mapping)
                == len(selected_filaments)
        ):
            first_filament = selected_filaments[0]
            first_ams_slot = selected_ams_mapping[0]

            same_filament = all(
                item == first_filament
                for item in selected_filaments
            )
            same_ams_slot = all(
                value == first_ams_slot
                for value in selected_ams_mapping
            )

            if same_filament and same_ams_slot:
                print(
                    "WYLYN3D_SINGLE_FILAMENT_NORMALIZE_V1 "
                    f"collapsed "
                    f"{len(selected_filaments)} identical "
                    f"filament refs and AMS mappings to 1",
                    flush=True,
                )

                selected_filaments = [
                    first_filament
                ]
                selected_ams_mapping = [
                    first_ams_slot
                ]

        slice_payload: dict[str, Any] = {
            "printer_preset":
                printer_preset,
            "process_preset":
                process_preset,
            "filament_presets":
                selected_filaments,
            "plate": payload.plate,
            "export_3mf": True,
            "use_embedded_settings":
                False,
        }

        if payload.process_overrides is not None:
            safe_overrides = payload.process_overrides.model_dump(exclude_none=True)
            if safe_overrides:
                slice_payload["process_overrides"] = safe_overrides

        bed_type = pipeline.get(
            "bed_type"
        )

        if (
            isinstance(bed_type, str)
            and bed_type.strip()
        ):
            slice_payload["bed_type"] = (
                bed_type.strip()
            )

        print(
            "WYLYN3D_PREPARE_TRACE_V1 OUT "
            f"source={payload.source_library_file_id} "
            f"pipeline_id={pipeline_id} "
            f"slice_payload={slice_payload!r}",
            flush=True,
        )

        slice_raw = await bambuddy_request(
            method="POST",
            path=(
                "/api/v1/library/files/"
                f"{payload.source_library_file_id}"
                "/slice"
            ),
            operation=(
                "lancer le tranchage"
            ),
            json_body=slice_payload,
            timeout_seconds=180.0,
        )

        slice_result = unwrap_data(
            slice_raw
        )

        print(
            "WYLYN3D_PREPARE_TRACE_V1 RESULT "
            f"slice_result={slice_result!r}",
            flush=True,
        )

        if not isinstance(
            slice_result,
            dict,
        ):
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy n'a pas retourné "
                    "de travail de tranchage "
                    "valide."
                ),
            )

        job_id = (
            slice_result.get("job_id")
            or slice_result.get(
                "slice_job_id"
            )
            or slice_result.get("id")
        )

        try:
            job_id = int(job_id)
        except (
            TypeError,
            ValueError,
        ) as exc:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy n'a pas retourné "
                    "l'identifiant du tranchage."
                ),
            ) from exc

        return {
            **slice_result,
            "job_id": job_id,
            "slice_job_id": job_id,
            "source_library_file_id":
                payload
                .source_library_file_id,
            "pipeline_id": pipeline_id,
            "pipeline_name":
                pipeline.get("name"),
            "target_printer_id":
                pipeline.get(
                    "target_printer_id"
                ),
            "plate": payload.plate,
            "filament_presets":
                selected_filaments,
            "ams_mapping":
                selected_ams_mapping,
            "print_started": False,
            "queued": False,
        }

    # WYLYN3D_QUEUE_PREPARED_V1
    @router.post(
        "/api/mobile/queue/prepared"
    )
    async def queue_prepared_file(
        payload: MobilePreparedQueueInput,
    ) -> Any:
        if (
            not payload.ams_mapping
            or not all(
                isinstance(value, int)
                and value >= 0
                for value
                in payload.ams_mapping
            )
        ):
            raise HTTPException(
                status_code=422,
                detail=(
                    "La sélection des "
                    "emplacements AMS est invalide."
                ),
            )

        # WYLYN3D_QUEUE_PLATE_SAFETY_V1
        #
        # Bambuddy n'emploie pas "0" de la même manière partout :
        # - au dispatch, `item.plate_id or 1` transforme 0 en plateau 1 ;
        # - le contrôle de quantité filament transmet en revanche le 0 brut
        #   à extract_filament_requirements(), ce qui peut produire 0 g requis.
        #
        # Wylyn3D doit donc toujours créer un élément de file avec un vrai
        # numéro de plateau (>0). Si l'utilisateur avait choisi "tous" (0),
        # on n'autorise la mise en file que si le fichier préparé contient
        # réellement un seul plateau imprimable. Le vrai multi-plateaux sera
        # géré plus tard sous forme de plusieurs éléments / batch.
        effective_plate_id = payload.plate_id

        try:
            effective_plate_id = int(
                effective_plate_id
            )
        except (
            TypeError,
            ValueError,
        ):
            effective_plate_id = 0

        async def _plate_usage_grams(
            plate_id: int,
        ) -> float:
            requirements_raw = await bambuddy_request(
                method="GET",
                path=(
                    "/api/v1/library/files/"
                    f"{payload.library_file_id}"
                    "/filament-requirements"
                    f"?plate_id={plate_id}"
                ),
                operation=(
                    "vérifier le plateau préparé"
                ),
            )

            requirements = unwrap_data(
                requirements_raw
            )

            if not isinstance(
                requirements,
                dict,
            ):
                return 0.0

            filaments = requirements.get(
                "filaments"
            )

            if not isinstance(
                filaments,
                list,
            ):
                return 0.0

            total = 0.0

            for filament in filaments:
                if not isinstance(
                    filament,
                    dict,
                ):
                    continue

                value = (
                    filament.get("used_grams")
                    if filament.get(
                        "used_grams"
                    ) is not None
                    else filament.get(
                        "used_g"
                    )
                )

                try:
                    total += max(
                        0.0,
                        float(value or 0.0),
                    )
                except (
                    TypeError,
                    ValueError,
                ):
                    continue

            return total

        if effective_plate_id <= 0:
            detected_plate_ids: list[int] = []

            try:
                plates_raw = await bambuddy_request(
                    method="GET",
                    path=(
                        "/api/v1/library/files/"
                        f"{payload.library_file_id}"
                        "/plates"
                    ),
                    operation=(
                        "lire les plateaux du "
                        "fichier préparé"
                    ),
                )

                plates_data = unwrap_data(
                    plates_raw
                )

                def collect_plate_ids(
                    value: Any,
                ) -> None:
                    if isinstance(
                        value,
                        dict,
                    ):
                        for key in (
                            "plate_id",
                            "plate_index",
                            "plate_number",
                        ):
                            if key not in value:
                                continue

                            try:
                                candidate = int(
                                    value[key]
                                )
                            except (
                                TypeError,
                                ValueError,
                            ):
                                continue

                            if candidate > 0:
                                detected_plate_ids.append(
                                    candidate
                                )

                        for child in value.values():
                            collect_plate_ids(
                                child
                            )

                    elif isinstance(
                        value,
                        list,
                    ):
                        for child in value:
                            collect_plate_ids(
                                child
                            )

                collect_plate_ids(
                    plates_data
                )

            except Exception:
                detected_plate_ids = []

            detected_plate_ids = sorted(
                set(detected_plate_ids)
            )

            if not detected_plate_ids:
                consecutive_empty = 0
                found_any = False

                for candidate in range(
                    1,
                    33,
                ):
                    grams = await _plate_usage_grams(
                        candidate
                    )

                    if grams > 0:
                        detected_plate_ids.append(
                            candidate
                        )
                        found_any = True
                        consecutive_empty = 0
                    else:
                        consecutive_empty += 1

                    if (
                        found_any
                        and consecutive_empty >= 3
                    ):
                        break

            detected_plate_ids = sorted(
                set(detected_plate_ids)
            )

            if len(detected_plate_ids) == 1:
                effective_plate_id = (
                    detected_plate_ids[0]
                )

                print(
                    "WYLYN3D_QUEUE_PLATE_SAFETY_V1 "
                    f"plate 0 normalized to "
                    f"{effective_plate_id} for "
                    f"library file "
                    f"{payload.library_file_id}",
                    flush=True,
                )

            elif len(detected_plate_ids) > 1:
                raise HTTPException(
                    status_code=409,
                    detail=(
                        "Le fichier préparé contient "
                        "plusieurs plateaux imprimables "
                        f"({detected_plate_ids}). "
                        "Choisis un plateau précis avant "
                        "de l'ajouter à la file. "
                        "La mise en file de « tous les "
                        "plateaux » sera gérée plus tard "
                        "comme un batch sécurisé."
                    ),
                )

            else:
                raise HTTPException(
                    status_code=422,
                    detail=(
                        "Impossible d'identifier un "
                        "plateau imprimable dans le "
                        "fichier préparé."
                    ),
                )

        required_grams = await _plate_usage_grams(
            effective_plate_id
        )

        if required_grams <= 0:
            raise HTTPException(
                status_code=409,
                detail=(
                    "Le plateau sélectionné ne contient "
                    "aucune consommation filament "
                    "mesurable. La mise en file est "
                    "bloquée par sécurité."
                ),
            )

        print(
            "WYLYN3D_QUEUE_PLATE_SAFETY_V1 "
            f"queue plate={effective_plate_id} "
            f"required_grams={required_grams:.2f}",
            flush=True,
        )

        queue_payload: dict[str, Any] = {
            "printer_id":
                payload.printer_id,
            "library_file_id":
                payload.library_file_id,
            "manual_start": True,
            "insert_at_top": False,
            "skip_filament_check": False,
            "ams_mapping":
                list(payload.ams_mapping),
            "plate_id":
                effective_plate_id,
            "bed_levelling": "auto",
            "flow_cali": "auto",
            "vibration_cali": True,
            "layer_inspect": False,
            "timelapse": False,
            "use_ams": True,
            "nozzle_offset_cali":
                "auto",
            "cleanup_library_after_dispatch":
                False,
        }

        queue_payload = {
            key: value
            for key, value
            in queue_payload.items()
            if value is not None
        }

        queue_raw = await bambuddy_request(
            method="POST",
            path="/api/v1/queue/",
            operation=(
                "ajouter le fichier "
                "à la file d'impression"
            ),
            json_body=queue_payload,
        )

        queue_item = unwrap_data(
            queue_raw
        )

        if not isinstance(
            queue_item,
            dict,
        ):
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy n'a pas retourné "
                    "d'élément de file valide."
                ),
            )

        queue_id = queue_item.get("id")

        try:
            queue_id = int(queue_id)
        except (
            TypeError,
            ValueError,
        ) as exc:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy n'a pas retourné "
                    "l'identifiant de la file."
                ),
            ) from exc

        return {
            **queue_item,
            "id": queue_id,
            "queue_item_id": queue_id,
            "manual_start": True,
            "started": False,
            "print_started": False,
        }

    # WYLYN3D_SLICE_JOB_NORMALIZE_V2
    # WYLYN3D_ACTIVE_QUEUE_RECOVERY_V1
    async def _wylyn_active_queue_item(
        printer_id: int = 1,
    ) -> dict[str, Any] | None:
        raw = await bambuddy_request(
            method="GET",
            path="/api/v1/queue/",
            operation="lire la file d'impression",
        )

        value = unwrap_data(raw)

        if isinstance(value, dict):
            for key in (
                "items",
                "queue",
                "results",
                "data",
            ):
                candidate = value.get(key)

                if isinstance(candidate, list):
                    value = candidate
                    break

                if (
                    isinstance(candidate, dict)
                    and isinstance(
                        candidate.get("items"),
                        list,
                    )
                ):
                    value = candidate["items"]
                    break

        if not isinstance(value, list):
            return None

        terminal = {
            "completed",
            "cancelled",
            "canceled",
            "failed",
            "deleted",
            "removed",
            "stopped",
        }

        candidates: list[dict[str, Any]] = []

        for item in value:
            if not isinstance(item, dict):
                continue

            try:
                item_printer = int(
                    item.get("printer_id")
                    or printer_id
                )
            except (TypeError, ValueError):
                continue

            if item_printer != printer_id:
                continue

            state = str(
                item.get("status")
                or item.get("state")
                or ""
            ).strip().lower()

            if state in terminal:
                continue

            candidates.append(item)

        if not candidates:
            return None

        return max(
            candidates,
            key=lambda item:
                int(item.get("id") or 0),
        )


    @router.get(
        "/api/mobile/queue/active"
    )
    async def mobile_active_queue(
        printer_id: int = 1,
    ) -> Any:
        item = await _wylyn_active_queue_item(
            printer_id=printer_id
        )

        status_raw = await bambuddy_request(
            method="GET",
            path=(
                f"/api/v1/printers/"
                f"{printer_id}/status"
            ),
            operation="lire l'état de l'imprimante",
        )

        status = unwrap_data(status_raw)

        if not isinstance(status, dict):
            status = {}

        if item is None:
            return {
                "active": False,
                "printer": {
                    "id": printer_id,
                    "connected":
                        status.get("connected"),
                    "state":
                        status.get("state"),
                    "awaiting_plate_clear":
                        status.get(
                            "awaiting_plate_clear"
                        ),
                },
            }

        library_file_id = (
            item.get("library_file_id")
            or item.get("file_id")
        )

        filename = (
            item.get("filename")
            or item.get("file_name")
            or item.get("name")
        )

        if (
            not filename
            and library_file_id is not None
        ):
            try:
                file_raw = await bambuddy_request(
                    method="GET",
                    path=(
                        "/api/v1/library/files/"
                        f"{int(library_file_id)}"
                    ),
                    operation="lire le fichier préparé",
                )

                file_data = unwrap_data(
                    file_raw
                )

                if isinstance(file_data, dict):
                    filename = (
                        file_data.get("filename")
                        or file_data.get("name")
                        or file_data.get(
                            "display_name"
                        )
                    )
            except Exception:
                filename = None

        return {
            "active": True,
            "queue": {
                "id": item.get("id"),
                "status":
                    item.get("status")
                    or item.get("state"),
                "printer_id":
                    item.get("printer_id")
                    or printer_id,
                "library_file_id":
                    library_file_id,
                "filename": filename,
                "plate_id":
                    item.get("plate_id"),
                "bed_type":
                    item.get("bed_type"),
                "manual_start":
                    item.get("manual_start"),
                "scheduled_time":
                    item.get("scheduled_time"),
                "skip_filament_check":
                    item.get(
                        "skip_filament_check"
                    ),
                "ams_mapping":
                    item.get("ams_mapping")
                    or [],
                "use_ams":
                    item.get("use_ams"),
            },
            "printer": {
                "id": printer_id,
                "name":
                    status.get("name"),
                "connected":
                    status.get("connected"),
                "state":
                    status.get("state"),
                "awaiting_plate_clear":
                    status.get(
                        "awaiting_plate_clear"
                    ),
                "current_print":
                    status.get("current_print"),
                "progress":
                    status.get("progress"),
            },
        }


    # WYLYN3D_CLEAR_PLATE_SAFE_V1
    @router.post(
        "/api/mobile/printer/"
        "{printer_id}/clear-plate"
    )
    async def mobile_clear_plate_safe(
        printer_id: int = Path(gt=0),
    ) -> Any:
        status_raw = await bambuddy_request(
            method="GET",
            path=(
                f"/api/v1/printers/"
                f"{printer_id}/status"
            ),
            operation="vérifier le plateau",
        )

        status = unwrap_data(status_raw)

        if not isinstance(status, dict):
            raise HTTPException(
                status_code=502,
                detail="État imprimante invalide.",
            )

        if (
            status.get(
                "awaiting_plate_clear"
            )
            is not True
        ):
            return {
                "ok": True,
                "already_clear": True,
                "awaiting_plate_clear":
                    False,
                "message":
                    "Le plateau est déjà "
                    "considéré comme libre.",
            }

        state = str(
            status.get("state")
            or ""
        ).strip().lower()

        if state in {
            "printing",
            "running",
            "pause",
            "paused",
            "preparing",
        }:
            raise HTTPException(
                status_code=409,
                detail=(
                    "Impossible de marquer le "
                    "plateau libre pendant une "
                    "impression active."
                ),
            )

        queue_raw = await bambuddy_request(
            method="GET",
            path="/api/v1/queue/",
            operation=(
                "vérifier la file avant "
                "de libérer le plateau"
            ),
        )

        queue_value = unwrap_data(
            queue_raw
        )

        if isinstance(queue_value, dict):
            for key in (
                "items",
                "queue",
                "results",
                "data",
            ):
                candidate = queue_value.get(
                    key
                )

                if isinstance(candidate, list):
                    queue_value = candidate
                    break

                if (
                    isinstance(candidate, dict)
                    and isinstance(
                        candidate.get(
                            "items"
                        ),
                        list,
                    )
                ):
                    queue_value = candidate[
                        "items"
                    ]
                    break

        if not isinstance(queue_value, list):
            queue_value = []

        terminal = {
            "completed",
            "cancelled",
            "canceled",
            "failed",
            "deleted",
            "removed",
            "stopped",
        }

        unsafe_items: list[int] = []

        for item in queue_value:
            if not isinstance(item, dict):
                continue

            try:
                item_printer = int(
                    item.get("printer_id")
                    or 0
                )
            except (TypeError, ValueError):
                continue

            if item_printer != printer_id:
                continue

            item_state = str(
                item.get("status")
                or item.get("state")
                or ""
            ).strip().lower()

            if item_state in terminal:
                continue

            if item.get("manual_start") is not True:
                try:
                    unsafe_items.append(
                        int(item.get("id") or 0)
                    )
                except (TypeError, ValueError):
                    unsafe_items.append(0)

        if unsafe_items:
            raise HTTPException(
                status_code=409,
                detail=(
                    "Sécurité Wylyn3D : une "
                    "tâche de cette imprimante "
                    "a déjà été libérée pour "
                    "démarrage automatique "
                    f"(file {unsafe_items}). "
                    "Le plateau ne sera pas "
                    "marqué libre depuis Wylyn3D."
                ),
            )

        result_raw = await bambuddy_request(
            method="POST",
            path=(
                f"/api/v1/printers/"
                f"{printer_id}/clear-plate"
            ),
            operation="marquer le plateau libre",
        )

        after_raw = await bambuddy_request(
            method="GET",
            path=(
                f"/api/v1/printers/"
                f"{printer_id}/status"
            ),
            operation=(
                "confirmer que le plateau "
                "est libre"
            ),
        )

        after = unwrap_data(
            after_raw
        )

        if not isinstance(after, dict):
            after = {}

        return {
            "ok": (
                after.get(
                    "awaiting_plate_clear"
                )
                is not True
            ),
            "already_clear": False,
            "awaiting_plate_clear":
                after.get(
                    "awaiting_plate_clear"
                ),
            "printer_state":
                after.get("state"),
            "result":
                unwrap_data(result_raw),
            "message":
                "Plateau marqué comme libre "
                "dans Bambuddy.",
        }


    # WYLYN3D_PRINT_PREFLIGHT_V6A
    #
    # Pré-vol en lecture seule pour « Imprimer maintenant ».
    # Aucune commande de lancement n'est envoyée ici.
    async def _mobile_print_preflight(
        item_id: int,
        expected_library_file_id: int | None = None,
        expected_job_id: int | None = None,
    ) -> dict[str, Any]:
        checks: list[dict[str, Any]] = []

        def add_check(
            key: str,
            label: str,
            ok: bool,
            detail: str,
            *,
            blocking: bool = True,
        ) -> None:
            checks.append({
                "key": key,
                "label": label,
                "ok": bool(ok),
                "blocking": bool(blocking),
                "detail": detail,
            })

        item_raw = await bambuddy_request(
            method="GET",
            path=f"/api/v1/queue/{item_id}",
            operation="lire l'élément de file",
        )

        item = unwrap_data(item_raw)

        if not isinstance(item, dict):
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy n'a pas retourné "
                    "un élément de file valide."
                ),
            )

        def positive_int(value: Any) -> int | None:
            try:
                number = int(value)
            except (TypeError, ValueError):
                return None

            return number if number > 0 else None

        library_file_id = positive_int(
            item.get("library_file_id")
            or item.get("file_id")
        )

        printer_id = positive_int(
            item.get("printer_id")
        ) or 1

        plate_id = positive_int(
            item.get("plate_id")
        )

        queue_state = str(
            item.get("status")
            or item.get("state")
            or ""
        ).strip().lower()

        terminal_states = {
            "completed",
            "cancelled",
            "canceled",
            "failed",
            "deleted",
            "removed",
            "stopped",
        }

        add_check(
            "queue_state",
            "Élément de file démarrable",
            queue_state not in terminal_states,
            f"état={queue_state or 'inconnu'}",
        )

        add_check(
            "manual_start",
            "Démarrage manuel conservé",
            item.get("manual_start") is True,
            f"manual_start={item.get('manual_start')!r}",
        )

        add_check(
            "not_scheduled",
            "Aucun horaire automatique",
            item.get("scheduled_time") in (None, ""),
            f"scheduled_time={item.get('scheduled_time')!r}",
        )

        add_check(
            "filament_safety",
            "Contrôle filament Bambuddy actif",
            item.get("skip_filament_check") is False,
            f"skip_filament_check={item.get('skip_filament_check')!r}",
        )

        add_check(
            "plate_id",
            "Plateau du modèle déterminé",
            plate_id is not None,
            f"plate_id={item.get('plate_id')!r}",
        )

        add_check(
            "library_file",
            "Fichier préparé identifié",
            library_file_id is not None,
            f"library_file_id={library_file_id!r}",
        )

        if (
            expected_library_file_id is not None
            and library_file_id is not None
        ):
            add_check(
                "expected_file",
                "Fichier attendu = fichier de la file",
                library_file_id == expected_library_file_id,
                (
                    f"attendu={expected_library_file_id}, "
                    f"file={library_file_id}"
                ),
            )
        elif expected_library_file_id is None:
            add_check(
                "expected_file",
                "Contexte du fichier fourni",
                False,
                "expected_library_file_id absent",
            )

        job_summary: dict[str, Any] = {
            "job_id": expected_job_id,
            "status": None,
            "used_embedded_settings": None,
            "library_file_id": None,
        }

        if expected_job_id is not None:
            job_raw = await bambuddy_request(
                method="GET",
                path=f"/api/v1/slice-jobs/{expected_job_id}",
                operation="vérifier le job de tranchage",
            )

            job = unwrap_data(job_raw)

            if isinstance(job, dict):
                job_status = str(
                    job.get("status")
                    or job.get("state")
                    or ""
                ).strip().lower()

                result = job.get("result")
                if not isinstance(result, dict):
                    result = {}

                job_file_id = positive_int(
                    result.get("library_file_id")
                    or result.get("sliced_library_file_id")
                    or result.get("output_library_file_id")
                )

                embedded = result.get(
                    "used_embedded_settings"
                )

                job_summary = {
                    "job_id": expected_job_id,
                    "status": job_status,
                    "used_embedded_settings": embedded,
                    "library_file_id": job_file_id,
                }

                add_check(
                    "slice_completed",
                    "Tranchage terminé",
                    job_status == "completed",
                    f"job={expected_job_id}, état={job_status or 'inconnu'}",
                )

                add_check(
                    "non_embedded",
                    "Profil sélectionné réellement appliqué",
                    embedded is False,
                    f"used_embedded_settings={embedded!r}",
                )

                add_check(
                    "job_file_match",
                    "Job = fichier de la file",
                    (
                        library_file_id is not None
                        and job_file_id == library_file_id
                    ),
                    (
                        f"job_file={job_file_id!r}, "
                        f"queue_file={library_file_id!r}"
                    ),
                )
            else:
                add_check(
                    "slice_job",
                    "Job de tranchage lisible",
                    False,
                    f"job={expected_job_id}",
                )
        else:
            add_check(
                "slice_job",
                "Contexte du tranchage fourni",
                False,
                "expected_job_id absent",
            )

        requirements: list[dict[str, Any]] = []
        required_grams = 0.0
        required_types: list[str] = []

        if library_file_id and plate_id:
            req_raw = await bambuddy_request(
                method="GET",
                path=(
                    f"/api/v1/library/files/{library_file_id}"
                    "/filament-requirements"
                    f"?plate_id={plate_id}"
                ),
                operation="calculer le filament nécessaire",
            )

            req_data = unwrap_data(req_raw)

            if isinstance(req_data, dict):
                raw_filaments = req_data.get("filaments")

                if isinstance(raw_filaments, list):
                    for filament in raw_filaments:
                        if not isinstance(filament, dict):
                            continue

                        used = filament.get("used_grams")
                        if used is None:
                            used = filament.get("used_g")

                        try:
                            grams = max(
                                0.0,
                                float(used or 0.0),
                            )
                        except (TypeError, ValueError):
                            grams = 0.0

                        material = str(
                            filament.get("type")
                            or filament.get("material")
                            or ""
                        ).strip().upper()

                        if grams <= 0:
                            continue

                        requirements.append({
                            "slot_id": filament.get("slot_id"),
                            "material": material or None,
                            "used_grams": grams,
                            "used_meters": filament.get("used_meters"),
                            "color": filament.get("color"),
                            "tray_info_idx": filament.get("tray_info_idx"),
                        })

                        required_grams += grams

                        if material:
                            required_types.append(material)

        add_check(
            "required_grams",
            "Quantité nécessaire calculée",
            required_grams > 0,
            f"{required_grams:.2f} g",
        )

        bed_type = str(
            item.get("bed_type")
            or ""
        ).strip()

        add_check(
            "bed_type",
            "Type de plateau requis connu",
            bool(bed_type),
            bed_type or "inconnu",
        )

        status_raw = await bambuddy_request(
            method="GET",
            path=f"/api/v1/printers/{printer_id}/status",
            operation="lire l'état de l'imprimante",
        )

        status = unwrap_data(status_raw)

        if not isinstance(status, dict):
            raise HTTPException(
                status_code=502,
                detail=(
                    "L'état de l'imprimante "
                    "a un format inattendu."
                ),
            )

        connected = status.get("connected") is True
        printer_state = str(
            status.get("state")
            or ""
        ).strip().lower()

        awaiting_plate_clear = (
            status.get("awaiting_plate_clear") is True
        )

        busy_states = {
            "printing",
            "running",
            "pause",
            "paused",
            "preparing",
        }

        hard_failure_states = {
            "offline",
            "disconnected",
            "error",
        }

        add_check(
            "printer_connected",
            "Imprimante connectée",
            connected,
            f"connected={status.get('connected')!r}",
        )

        add_check(
            "printer_not_busy",
            "Imprimante non occupée",
            printer_state not in busy_states,
            f"état={printer_state or 'inconnu'}",
        )

        add_check(
            "printer_state",
            "Connexion imprimante opérationnelle",
            printer_state not in hard_failure_states,
            f"état={printer_state or 'inconnu'}",
        )

        # WYLYN3D_HMS_PREFLIGHT_V6B
        hms_present = "hms_errors" in status
        hms_errors = status.get("hms_errors")
        if not isinstance(hms_errors, list):
            hms_errors = []

        add_check(
            "hms_errors",
            "Aucune erreur imprimante signalée",
            not hms_errors,
            (
                "aucune erreur HMS"
                if not hms_errors
                else f"HMS={hms_errors!r}"
            ),
            blocking=hms_present,
        )

        add_check(
            "plate_clear",
            "Plateau précédent libéré",
            not awaiting_plate_clear,
            (
                "awaiting_plate_clear="
                f"{awaiting_plate_clear!r}"
            ),
        )

        mapping_raw = item.get("ams_mapping")
        mapping: list[int] = []

        if isinstance(mapping_raw, list):
            for raw in mapping_raw:
                try:
                    value = int(raw)
                except (TypeError, ValueError):
                    continue

                if value >= 0:
                    mapping.append(value)

        add_check(
            "ams_mapping",
            "Mapping AMS présent",
            bool(mapping),
            f"ams_mapping={mapping!r}",
        )

        remaining_map: dict[Any, Any] = {}

        try:
            remain_raw = await bambuddy_request(
                method="GET",
                path=(
                    f"/api/v1/printers/{printer_id}/"
                    "inventory-remain"
                ),
                operation="lire les quantités AMS",
            )

            remain_data = unwrap_data(remain_raw)

            if isinstance(remain_data, dict):
                candidate = remain_data.get(
                    "inventory_remain_g",
                    remain_data,
                )

                if isinstance(candidate, dict):
                    remaining_map = candidate

        except Exception:
            remaining_map = {}

        loaded_by_global: dict[int, dict[str, Any]] = {}

        ams_units = status.get("ams")
        if not isinstance(ams_units, list):
            ams_units = []

        for ams in ams_units:
            if not isinstance(ams, dict):
                continue

            try:
                ams_id = int(ams.get("id", 0))
            except (TypeError, ValueError):
                continue

            trays = ams.get("tray")
            if not isinstance(trays, list):
                continue

            for tray in trays:
                if not isinstance(tray, dict):
                    continue

                if not tray.get("exists"):
                    continue

                try:
                    tray_id = int(tray.get("id", 0))
                except (TypeError, ValueError):
                    continue

                global_tray_id = (
                    ams_id
                    if ams_id >= 128
                    else ams_id * 4 + tray_id
                )

                remaining = remaining_map.get(
                    str(global_tray_id)
                )

                if remaining is None:
                    remaining = remaining_map.get(
                        global_tray_id
                    )

                try:
                    remaining_g = (
                        float(remaining)
                        if remaining is not None
                        else None
                    )
                except (TypeError, ValueError):
                    remaining_g = None

                loaded_by_global[global_tray_id] = {
                    "mapping_value": global_tray_id,
                    "physical_slot": (
                        global_tray_id + 1
                        if ams_id < 128
                        else None
                    ),
                    "ams_id": ams_id,
                    "tray_id": tray_id,
                    "material": str(
                        tray.get("tray_type")
                        or ""
                    ).strip().upper() or None,
                    "subtype": tray.get("tray_sub_brands"),
                    "color": tray.get("tray_color"),
                    "remain_percent": tray.get("remain"),
                    "remaining_g": remaining_g,
                    "tray_info_idx": tray.get("tray_info_idx"),
                    "tray_uuid": tray.get("tray_uuid"),
                    "tag_uid": tray.get("tag_uid"),
                }

        ams_slots = [
            loaded_by_global.get(value)
            for value in mapping
        ]

        missing_slots = [
            value
            for value, slot
            in zip(mapping, ams_slots)
            if slot is None and value not in (254, 255)
        ]

        add_check(
            "ams_slots_loaded",
            "Slot(s) AMS réellement chargé(s)",
            bool(mapping) and not missing_slots,
            (
                "OK"
                if not missing_slots
                else f"slot(s) absent(s)={missing_slots}"
            ),
        )

        live_materials = [
            (
                required_types[index]
                if value in (254, 255) and index < len(required_types)
                else str(slot.get("material") or "").upper()
            )
            for index, (value, slot)
            in enumerate(zip(mapping, ams_slots))
            if isinstance(slot, dict) or value in (254, 255)
        ]

        material_match = bool(
            required_types
            and live_materials
            and len(live_materials) == len(mapping)
            and all(
                (
                    index < len(required_types)
                    and material == required_types[index]
                )
                for index, material
                in enumerate(live_materials)
            )
        )

        if len(required_types) == 1 and len(live_materials) == 1:
            material_match = (
                live_materials[0]
                == required_types[0]
            )

        add_check(
            "material_match",
            "Matière G-code = matière AMS",
            material_match,
            (
                f"requis={required_types!r}, "
                f"AMS={live_materials!r}"
            ),
        )

        # WYLYN3D_AUTOREFILL_PREFLIGHT_V6C
        def _wylyn_refill_signature(
            slot: dict[str, Any],
        ) -> tuple[str, str, str, str]:
            return (
                str(slot.get("material") or "").strip().upper(),
                str(slot.get("subtype") or "").strip().upper(),
                str(slot.get("color") or "").replace("#", "").strip().upper(),
                str(slot.get("tray_info_idx") or "").strip().upper(),
            )

        ams_filament_backup_enabled = (
            status.get("ams_filament_backup") is True
        )

        quantity_known = True
        quantity_ok = True
        quantity_details: list[str] = []

        autorefill_used = False
        autorefill_groups: list[dict[str, Any]] = []
        claimed_backup_ids: set[int] = set(mapping)

        for index, slot in enumerate(ams_slots):
            if not isinstance(slot, dict):
                quantity_known = False
                quantity_ok = False
                continue

            remaining_g = slot.get("remaining_g")

            if remaining_g is None:
                quantity_known = False
                quantity_details.append(
                    f"AMS {slot.get('physical_slot')}: quantité exacte inconnue"
                )
                continue

            needed = (
                requirements[index]["used_grams"]
                if index < len(requirements)
                else required_grams
            )

            primary_remaining = float(remaining_g)
            needed_g = float(needed)

            if primary_remaining >= needed_g:
                quantity_details.append(
                    (
                        f"AMS {slot.get('physical_slot')}: "
                        f"{primary_remaining:.1f} g disponibles / "
                        f"{needed_g:.1f} g requis"
                    )
                )
                continue

            signature = _wylyn_refill_signature(slot)
            signature_complete = all(signature)
            backup_slots: list[dict[str, Any]] = []

            if ams_filament_backup_enabled and signature_complete:
                for global_id, candidate in loaded_by_global.items():
                    if global_id in claimed_backup_ids:
                        continue
                    if not isinstance(candidate, dict):
                        continue
                    if _wylyn_refill_signature(candidate) != signature:
                        continue
                    if candidate.get("remaining_g") is None:
                        continue
                    backup_slots.append(candidate)

            backup_total = sum(
                float(candidate.get("remaining_g") or 0.0)
                for candidate in backup_slots
            )
            secured_total = primary_remaining + backup_total
            enough = bool(backup_slots) and secured_total >= needed_g

            if enough:
                autorefill_used = True

                for candidate in backup_slots:
                    claimed_backup_ids.add(
                        int(candidate.get("mapping_value"))
                    )

                autorefill_groups.append({
                    "primary": {
                        "mapping_value": slot.get("mapping_value"),
                        "physical_slot": slot.get("physical_slot"),
                        "remaining_g": round(primary_remaining, 3),
                        "signature": signature,
                    },
                    "backups": [
                        {
                            "mapping_value": candidate.get("mapping_value"),
                            "physical_slot": candidate.get("physical_slot"),
                            "remaining_g": round(
                                float(candidate.get("remaining_g") or 0.0),
                                3,
                            ),
                        }
                        for candidate in backup_slots
                    ],
                    "secured_total_g": round(secured_total, 3),
                    "required_g": round(needed_g, 3),
                })

                backup_text = " + ".join(
                    (
                        f"AMS {candidate.get('physical_slot')} "
                        f"{float(candidate.get('remaining_g') or 0.0):.1f} g"
                    )
                    for candidate in backup_slots
                )

                quantity_details.append(
                    (
                        f"AMS {slot.get('physical_slot')} "
                        f"{primary_remaining:.1f} g + secours Auto-Refill "
                        f"{backup_text} = {secured_total:.1f} g disponibles / "
                        f"{needed_g:.1f} g requis"
                    )
                )
            else:
                quantity_ok = False

                if not ams_filament_backup_enabled:
                    reason = "Auto-Refill imprimante désactivé"
                elif not signature_complete:
                    reason = "identité filament incomplète"
                elif not backup_slots:
                    reason = "aucun secours strictement identique"
                else:
                    reason = f"total avec secours {secured_total:.1f} g"

                quantity_details.append(
                    (
                        f"AMS {slot.get('physical_slot')}: "
                        f"{primary_remaining:.1f} g disponibles / "
                        f"{needed_g:.1f} g requis — {reason}"
                    )
                )

        add_check(
            "quantity_live",
            (
                "Quantité filament suffisante avec Auto-Refill"
                if autorefill_used
                else "Quantité AMS mesurée suffisante"
            ),
            quantity_ok if quantity_known else True,
            (
                " ; ".join(quantity_details)
                if quantity_details
                else "quantité exacte non disponible"
            ),
            blocking=quantity_known,
        )

        if autorefill_used:
            add_check(
                "ams_autorefill",
                "Secours AMS Auto-Refill validé",
                ams_filament_backup_enabled,
                (
                    "ams_filament_backup=True ; "
                    + " ; ".join(
                        (
                            f"AMS {group['primary']['physical_slot']} → "
                            + ", ".join(
                                f"AMS {backup['physical_slot']}"
                                for backup in group["backups"]
                            )
                        )
                        for group in autorefill_groups
                    )
                ),
            )

        # WYLYN3D_BAMBU_STUDIO_PREFLIGHT_V1
        #
        # Une tâche envoyée à Wylyn-QueueLAN depuis Bambu Studio
        # est déjà tranchée, mais Bambuddy ne lui associe pas les
        # identifiants internes du pipeline Wylyn3D.
        #
        # Les contrôles propres au pipeline local sont alors
        # informatifs. Les sécurités réelles restent bloquantes :
        # état de file, démarrage manuel, contrôle filament actif,
        # imprimante connectée et libre, HMS, plateau et validation
        # physique du plateau.
        bambu_studio_handoff = (
            library_file_id is None
            and expected_library_file_id is None
            and expected_job_id is None
            and item.get("manual_start") is True
            and item.get("skip_filament_check") is False
        )

        if bambu_studio_handoff:
            delegated_checks = {
                "library_file": (
                    "Fichier externe Bambu Studio reconnu",
                    "identifiant interne Wylyn3D non requis",
                ),
                "expected_file": (
                    "Contexte fichier interne non requis",
                    "tâche déjà préparée par Bambu Studio",
                ),
                "slice_job": (
                    "Tranchage Bambu Studio reconnu",
                    "job de tranchage Wylyn3D non requis",
                ),
                "required_grams": (
                    "Quantité contrôlée par Bambuddy au démarrage",
                    "contrôle réel conservé : skip_filament_check=False",
                ),
                "ams_mapping": (
                    "Mapping AMS délégué à Bambuddy",
                    "contrôle réel conservé : skip_filament_check=False",
                ),
                "ams_slots_loaded": (
                    "Chargement AMS délégué à Bambuddy",
                    "contrôle réel conservé : skip_filament_check=False",
                ),
                "material_match": (
                    "Compatibilité matière déléguée à Bambuddy",
                    "contrôle réel conservé : skip_filament_check=False",
                ),
            }

            for check in checks:
                replacement = delegated_checks.get(
                    str(check.get("key") or "")
                )

                if replacement is None:
                    continue

                label, detail = replacement
                check["label"] = label
                check["detail"] = detail
                check["ok"] = True
                check["blocking"] = False

            add_check(
                "bambu_studio_handoff",
                "Parcours Bambu Studio reconnu",
                True,
                (
                    "sécurités imprimante et contrôle filament "
                    "Bambuddy conservés"
                ),
                blocking=False,
            )

        blocking_failures = [
            check
            for check in checks
            if (
                check.get("blocking")
                and not check.get("ok")
            )
        ]

        return {
            "ok": not blocking_failures,
            "phase": "V6A_READ_ONLY",
            "launch_enabled": False,
            "queue": {
                "id": item_id,
                "state": queue_state,
                "library_file_id": library_file_id,
                "printer_id": printer_id,
                "plate_id": plate_id,
                "manual_start": item.get("manual_start"),
                "scheduled_time": item.get("scheduled_time"),
                "skip_filament_check": item.get("skip_filament_check"),
                "ams_mapping": mapping,
                "bed_type": bed_type or None,
            },
            "job": job_summary,
            "file": {
                "library_file_id": library_file_id,
                "plate_id": plate_id,
                "bed_type": bed_type or None,
                "required_grams": round(required_grams, 3),
                "required_types": required_types,
                "requirements": requirements,
            },
            "autorefill": {
                "printer_enabled":
                    ams_filament_backup_enabled,
                "used_for_job":
                    autorefill_used,
                "groups":
                    autorefill_groups,
            },
            "printer": {
                "id": printer_id,
                "name": status.get("name"),
                "connected": status.get("connected"),
                "state": status.get("state"),
                "awaiting_plate_clear": awaiting_plate_clear,
                "current_print": status.get("current_print"),
                "progress": status.get("progress"),
                "ams_filament_backup":
                    status.get("ams_filament_backup"),
                "hms_errors": hms_errors,
            },
            "ams": [
                slot
                for slot in ams_slots
                if isinstance(slot, dict)
            ],
            "checks": checks,
            "blocking_failures": [
                check.get("key")
                for check in blocking_failures
            ],
        }


    @router.get(
        "/api/mobile/queue/{item_id}/preflight"
    )
    async def mobile_queue_preflight(
        item_id: int = Path(gt=0),
        expected_library_file_id: int | None = None,
        expected_job_id: int | None = None,
    ) -> Any:
        return await _mobile_print_preflight(
            item_id=item_id,
            expected_library_file_id=expected_library_file_id,
            expected_job_id=expected_job_id,
        )


    # WYLYN3D_PRINT_START_V6B
    @router.post(
        "/api/mobile/queue/{item_id}/start-safe-v6"
    )
    async def mobile_queue_start_safe_v6(
        item_id: int = Path(gt=0),
        expected_library_file_id: int | None = None,
        expected_job_id: int | None = None,
        physical_bed_confirmed: bool = False,
        expected_printer_id: int | None = None,
    ) -> Any:
        if expected_printer_id is not None and expected_printer_id <= 0:
            raise HTTPException(status_code=400, detail="Imprimante cible invalide.")
        if physical_bed_confirmed is not True:
            raise HTTPException(
                status_code=409,
                detail=(
                    "Confirme d'abord que le plateau physique installé "
                    "correspond au plateau requis."
                ),
            )

        preflight = await _mobile_print_preflight(
            item_id=item_id,
            expected_library_file_id=expected_library_file_id,
            expected_job_id=expected_job_id,
        )

        if preflight.get("ok") is not True:
            failures = preflight.get("blocking_failures") or []
            raise HTTPException(
                status_code=409,
                detail=(
                    "Pré-vol refusé au moment du lancement : "
                    + ", ".join(str(value) for value in failures)
                ),
            )

        queue = preflight.get("queue") or {}
        printer = preflight.get("printer") or {}

        # La cible est recalculée côté Bridge après le prévol, jamais copiée
        # directement du navigateur. Protection contre un contexte Web périmé.
        if expected_printer_id is not None:
            try:
                actual_printer_id = int(printer.get("id"))
            except (TypeError, ValueError):
                actual_printer_id = 0
            if actual_printer_id != expected_printer_id:
                raise HTTPException(
                    status_code=409,
                    detail=(
                        "Imprimante modifiée depuis la préparation : "
                        f"attendue #{expected_printer_id}, tâche sur #{actual_printer_id or '?'} . "
                        "Actualise puis confirme la bonne machine."
                    ),
                )

        if queue.get("manual_start") is not True:
            raise HTTPException(
                status_code=409,
                detail="Cette tâche n'est plus en démarrage manuel. Actualise l'écran.",
            )

        if queue.get("skip_filament_check") is not False:
            raise HTTPException(
                status_code=409,
                detail="Le contrôle filament Bambuddy n'est pas actif.",
            )

        try:
            plate_id = int(queue.get("plate_id") or 0)
        except (TypeError, ValueError):
            plate_id = 0

        if plate_id <= 0:
            raise HTTPException(status_code=409, detail="Plateau d'impression indéterminé.")

        if printer.get("awaiting_plate_clear") is True:
            raise HTTPException(status_code=409, detail="Le plateau précédent doit être libéré.")

        if printer.get("connected") is not True:
            raise HTTPException(status_code=409, detail="L'imprimante n'est pas connectée.")

        hms_errors = printer.get("hms_errors")
        if isinstance(hms_errors, list) and hms_errors:
            raise HTTPException(status_code=409, detail="L'imprimante signale une erreur HMS.")

        start_raw = await bambuddy_request(
            method="POST",
            path=(
                f"/api/v1/queue/{item_id}/start"
                "?skip_filament_check=false"
            ),
            operation="transmettre le démarrage sécurisé à Bambuddy",
        )

        return {
            "ok": True,
            "start_requested": True,
            "actual_printing": False,
            "queue_id": item_id,
            "library_file_id": queue.get("library_file_id"),
            "plate_id": plate_id,
            "skip_filament_check": False,
            "message": (
                "Démarrage transmis à Bambuddy. Wylyn3D attend "
                "la confirmation réelle de l'imprimante."
            ),
            "bambuddy_result": unwrap_data(start_raw),
        }


    # WYLYN3D_SECURITY_PHASE1: route historique neutralisee.
    # Ne jamais deleguer sans confirmation physique et prevol complet.
    @router.post(
        "/api/mobile/queue/{item_id}/start"
    )
    async def start_mobile_queue_item(
        item_id: int = Path(gt=0),
    ) -> Any:
        raise HTTPException(
            status_code=410,
            detail=(
                "Ancienne route de demarrage desactivee. "
                "Utilise le prevol V6 et /start-safe-v6 avec "
                "confirmation du plateau et de l'imprimante."
            ),
        )


    @router.get(
        "/api/mobile/slice-jobs/{job_id}"
    )
    async def mobile_slice_job(
        job_id: int = Path(gt=0),
    ) -> Any:
        raw = await bambuddy_request(
            method="GET",
            path=(
                "/api/v1/slice-jobs/"
                f"{job_id}"
            ),
            operation=(
                "lire l'état du tranchage"
            ),
        )

        data = unwrap_data(raw)

        if not isinstance(data, dict):
            return raw

        preferred_keys = (
            "sliced_library_file_id",
            "output_library_file_id",
            "result_library_file_id",
            "generated_library_file_id",
            "destination_library_file_id",
        )

        def find_positive_int(
            value: Any,
            keys: tuple[str, ...],
        ) -> int | None:
            if isinstance(value, dict):
                for key in keys:
                    candidate = value.get(key)

                    try:
                        candidate_int = int(
                            candidate
                        )
                    except (
                        TypeError,
                        ValueError,
                    ):
                        candidate_int = 0

                    if candidate_int > 0:
                        return candidate_int

                for nested in value.values():
                    result = find_positive_int(
                        nested,
                        keys,
                    )

                    if result is not None:
                        return result

            elif isinstance(value, list):
                for nested in value:
                    result = find_positive_int(
                        nested,
                        keys,
                    )

                    if result is not None:
                        return result

            return None

        sliced_library_file_id = (
            find_positive_int(
                raw,
                preferred_keys,
            )
        )

        if sliced_library_file_id is None:
            for container_key in (
                "result",
                "output",
                "artifact",
                "file",
            ):
                nested = data.get(
                    container_key
                )

                result = find_positive_int(
                    nested,
                    ("library_file_id",),
                )

                if result is not None:
                    sliced_library_file_id = (
                        result
                    )
                    break

        normalized = dict(data)

        if sliced_library_file_id is not None:
            normalized[
                "sliced_library_file_id"
            ] = sliced_library_file_id

        return normalized

    # WYLYN3D_PRINTER_EMERGENCY_CONTROLS_V1
    # Contrôles déclenchés uniquement par l'utilisateur.

    async def _wylyn_printer_control(
        *,
        printer_id: int,
        action: str,
    ) -> Any:
        if printer_id <= 0:
            raise HTTPException(
                status_code=400,
                detail="Identifiant imprimante invalide.",
            )

        if action not in {
            "pause",
            "resume",
            "stop",
        }:
            raise HTTPException(
                status_code=400,
                detail="Action imprimante invalide.",
            )

        headers = {
            "X-API-Key": bambuddy_key,
            "Accept": "application/json",
            "Content-Type": "application/json",
        }

        target = (
            f"{bambuddy_url.rstrip('/')}"
            f"/api/v1/printers/{printer_id}"
            f"/print/{action}"
        )

        try:
            async with httpx.AsyncClient(
                timeout=httpx.Timeout(
                    20.0,
                    connect=8.0,
                ),
            ) as client:
                response = await client.post(
                    target,
                    headers=headers,
                )
        except httpx.RequestError as exc:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Impossible de joindre Bambuddy "
                    f"pour la commande {action} : {exc}"
                ),
            ) from exc

        if response.status_code >= 400:
            returned_status = (
                response.status_code
                if response.status_code < 500
                else 502
            )

            raise HTTPException(
                status_code=returned_status,
                detail=(
                    "Bambuddy a refusé la commande "
                    f"{action} : HTTP "
                    f"{response.status_code} — "
                    f"{response.text[:800]}"
                ),
            )

        body: Any = {}

        if response.content:
            try:
                body = response.json()
            except ValueError:
                body = {
                    "raw":
                        response.text[:1000],
                }

        return {
            "ok": True,
            "printer_id": printer_id,
            "action": action,
            "bambuddy": body,
        }


    @router.get(
        "/api/mobile/printer/"
        "{printer_id}/control-state"
    )
    async def wylyn_printer_control_state(
        printer_id: int,
    ) -> Any:
        if printer_id <= 0:
            raise HTTPException(
                status_code=400,
                detail="Identifiant imprimante invalide.",
            )

        headers = {
            "X-API-Key": bambuddy_key,
            "Accept": "application/json",
        }

        try:
            async with httpx.AsyncClient(
                timeout=httpx.Timeout(
                    15.0,
                    connect=8.0,
                ),
            ) as client:
                response = await client.get(
                    (
                        f"{bambuddy_url.rstrip('/')}"
                        f"/api/v1/printers/"
                        f"{printer_id}/status"
                    ),
                    headers=headers,
                )
        except httpx.RequestError as exc:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Impossible de lire l'état "
                    f"imprimante : {exc}"
                ),
            ) from exc

        if response.status_code >= 400:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy a refusé l'état "
                    f"imprimante : HTTP "
                    f"{response.status_code}"
                ),
            )

        try:
            data = response.json()
        except ValueError as exc:
            raise HTTPException(
                status_code=502,
                detail="État imprimante non JSON.",
            ) from exc

        if (
            isinstance(data, dict)
            and isinstance(data.get("data"), dict)
        ):
            data = data["data"]

        if (
            isinstance(data, dict)
            and isinstance(data.get("result"), dict)
        ):
            data = data["result"]

        if not isinstance(data, dict):
            data = {}

        return {
            "ok": True,
            "printer_id": printer_id,
            "connected":
                data.get("connected"),
            "state":
                data.get("state"),
            "current_print":
                data.get("current_print"),
            "progress":
                data.get("progress"),
            # WYLYN3D_PRINTER_ETA_V1
            "remaining_time":
                data.get("remaining_time"),
            "stg_cur":
                data.get("stg_cur"),
            "stg_cur_name":
                data.get("stg_cur_name"),
            "gcode_state":
                data.get("gcode_state"),
            "tray_now":
                data.get("tray_now"),
            "ams_status":
                data.get("ams_status"),
            "ams_filament_backup":
                data.get(
                    "ams_filament_backup"
                ),
        }


    @router.post(
        "/api/mobile/printer/"
        "{printer_id}/pause"
    )
    async def wylyn_printer_pause(
        printer_id: int,
    ) -> Any:
        return await _wylyn_printer_control(
            printer_id=printer_id,
            action="pause",
        )


    @router.post(
        "/api/mobile/printer/"
        "{printer_id}/resume"
    )
    async def wylyn_printer_resume(
        printer_id: int,
    ) -> Any:
        return await _wylyn_printer_control(
            printer_id=printer_id,
            action="resume",
        )


    @router.post(
        "/api/mobile/printer/"
        "{printer_id}/stop"
    )
    async def wylyn_printer_stop(
        printer_id: int,
    ) -> Any:
        return await _wylyn_printer_control(
            printer_id=printer_id,
            action="stop",
        )


    # WYLYN3D_CAMERA_PROXY_V1
    #
    # Le navigateur ne reçoit jamais BAMBUDDY_KEY ni le token caméra
    # temporaire. Le bridge obtient le token côté serveur et relaie
    # MJPEG/JPEG vers l'UI Wylyn3D.
    async def _wylyn_camera_token() -> str:
        raw = await bambuddy_request(
            method="POST",
            path="/api/v1/printers/camera/stream-token",
            operation="créer un accès caméra temporaire",
            timeout_seconds=15.0,
        )

        value = unwrap_data(raw)

        token = (
            value.get("token")
            if isinstance(value, dict)
            else None
        )

        if (
            not isinstance(token, str)
            or not token.strip()
        ):
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy n'a pas retourné "
                    "de jeton caméra valide."
                ),
            )

        return token.strip()


    @router.get(
        "/api/mobile/printer/"
        "{printer_id}/camera/snapshot"
    )
    async def mobile_camera_snapshot(
        printer_id: int = Path(gt=0),
    ) -> Response:
        token = await _wylyn_camera_token()

        timeout = httpx.Timeout(
            25.0,
            connect=10.0,
        )

        try:
            async with httpx.AsyncClient(
                timeout=timeout,
                follow_redirects=True,
            ) as client:
                response = await client.get(
                    (
                        f"{base_url}/api/v1/printers/"
                        f"{printer_id}/camera/snapshot"
                    ),
                    params={
                        "token": token,
                    },
                    headers={
                        "Accept": "image/jpeg",
                    },
                )
        except httpx.RequestError as exc:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Impossible de joindre la caméra "
                    f"Bambuddy : {exc}"
                ),
            ) from exc

        if response.status_code >= 400:
            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy a refusé le snapshot "
                    f"caméra : HTTP {response.status_code}"
                ),
            )

        content_type = (
            response.headers.get(
                "content-type",
                "image/jpeg",
            )
        )

        return Response(
            content=response.content,
            media_type=content_type.split(";")[0],
            headers={
                "Cache-Control":
                    "no-cache, no-store, must-revalidate",
            },
        )


    @router.get(
        "/api/mobile/printer/"
        "{printer_id}/camera/stream"
    )
    async def mobile_camera_stream(
        printer_id: int = Path(gt=0),
        fps: int = 5,
    ) -> StreamingResponse:
        fps = max(
            1,
            min(int(fps), 10),
        )

        token = await _wylyn_camera_token()

        client = httpx.AsyncClient(
            timeout=httpx.Timeout(
                None,
                connect=10.0,
                write=10.0,
                pool=10.0,
            ),
            follow_redirects=True,
        )

        request = client.build_request(
            "GET",
            (
                f"{base_url}/api/v1/printers/"
                f"{printer_id}/camera/stream"
            ),
            params={
                "token": token,
                "fps": fps,
            },
            headers={
                "Accept":
                    "multipart/x-mixed-replace",
            },
        )

        try:
            response = await client.send(
                request,
                stream=True,
            )
        except httpx.RequestError as exc:
            await client.aclose()

            raise HTTPException(
                status_code=502,
                detail=(
                    "Impossible d'ouvrir le flux "
                    f"caméra Bambuddy : {exc}"
                ),
            ) from exc

        if response.status_code >= 400:
            try:
                await response.aread()
            finally:
                await response.aclose()
                await client.aclose()

            raise HTTPException(
                status_code=502,
                detail=(
                    "Bambuddy a refusé le flux "
                    f"caméra : HTTP {response.status_code}"
                ),
            )

        content_type = response.headers.get(
            "content-type",
            "multipart/x-mixed-replace; boundary=frame",
        )

        async def relay():
            try:
                async for chunk in response.aiter_raw():
                    if chunk:
                        yield chunk
            finally:
                await response.aclose()
                await client.aclose()

        return StreamingResponse(
            relay(),
            media_type=content_type,
            headers={
                "Cache-Control":
                    "no-cache, no-store, must-revalidate",
                "X-Accel-Buffering": "no",
            },
        )

    return router
