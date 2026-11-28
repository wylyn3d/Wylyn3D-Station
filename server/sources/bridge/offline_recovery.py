from __future__ import annotations

import asyncio
import json
import os
import re
import sqlite3

import httpx
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

from fastapi import APIRouter, HTTPException, Response
from pydantic import BaseModel, Field


DB_PATH = Path(
    os.getenv(
        "WYLYN_DB",
        "/data/wylyn3d_bridge.sqlite3",
    )
)

router = APIRouter()

_EPOCH_RE = re.compile(
    r"^[A-Za-z0-9_-]{8,64}$"
)


def _utc_now() -> str:
    return datetime.now(
        timezone.utc
    ).isoformat()


def _db() -> sqlite3.Connection:
    connection = sqlite3.connect(
        DB_PATH
    )
    connection.row_factory = (
        sqlite3.Row
    )
    return connection


def _table_columns(
    connection: sqlite3.Connection,
    table: str,
) -> set[str]:
    return {
        str(row[1])
        for row in connection.execute(
            f"PRAGMA table_info({table})"
        ).fetchall()
    }


def _add_column_if_missing(
    connection: sqlite3.Connection,
    *,
    table: str,
    column: str,
    definition: str,
) -> None:
    columns = _table_columns(
        connection,
        table,
    )

    if column in columns:
        return

    connection.execute(
        f"ALTER TABLE {table} "
        f"ADD COLUMN {column} "
        f"{definition}"
    )


def ensure_schema() -> None:
    with _db() as connection:
        connection.executescript(
            """
            CREATE TABLE IF NOT EXISTS
            w3_pending_weight_state (
                spool_id INTEGER PRIMARY KEY,
                device_id TEXT NOT NULL,
                uid TEXT,
                gross_weight_g REAL NOT NULL,
                tare_weight_g REAL,
                device_epoch TEXT NOT NULL DEFAULT '',
                epoch_generation INTEGER NOT NULL DEFAULT 0,
                boot_counter INTEGER NOT NULL DEFAULT 0,
                source_seq INTEGER NOT NULL,
                event_id TEXT NOT NULL,
                measured_at TEXT NOT NULL,
                measurement_count INTEGER NOT NULL DEFAULT 1,
                sync_status TEXT NOT NULL DEFAULT 'pending',
                last_attempt_at TEXT,
                last_error TEXT,
                synced_at TEXT
            );

            CREATE TABLE IF NOT EXISTS
            w3_weight_event_receipts (
                event_id TEXT PRIMARY KEY,
                spool_id INTEGER NOT NULL,
                device_id TEXT NOT NULL DEFAULT '',
                device_epoch TEXT NOT NULL DEFAULT '',
                epoch_generation INTEGER NOT NULL DEFAULT 0,
                boot_counter INTEGER NOT NULL DEFAULT 0,
                source_seq INTEGER NOT NULL,
                received_at TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS
            w3_spool_tare_profiles (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                brand TEXT NOT NULL,
                spool_type TEXT NOT NULL,
                default_tare_g REAL NOT NULL,
                notes TEXT,
                active INTEGER NOT NULL DEFAULT 1,
                UNIQUE(brand, spool_type)
            );

            CREATE TABLE IF NOT EXISTS
            w3_spool_tare_assignments (
                spool_id INTEGER PRIMARY KEY,
                profile_id INTEGER,
                effective_tare_g REAL NOT NULL,
                source TEXT NOT NULL DEFAULT 'catalog',
                updated_at TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS
            w3_device_epoch_state (
                device_id TEXT PRIMARY KEY,
                current_epoch TEXT NOT NULL,
                current_generation INTEGER NOT NULL,
                last_boot_counter INTEGER NOT NULL,
                updated_at TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS
            w3_device_epoch_history (
                device_id TEXT NOT NULL,
                device_epoch TEXT NOT NULL,
                generation INTEGER NOT NULL,
                status TEXT NOT NULL,
                first_seen_at TEXT NOT NULL,
                last_seen_at TEXT NOT NULL,
                PRIMARY KEY (
                    device_id,
                    device_epoch
                )
            );

            CREATE UNIQUE INDEX IF NOT EXISTS
            idx_w3_device_epoch_generation
            ON w3_device_epoch_history (
                device_id,
                generation
            );
            """
        )

        # Migration V1/V2 -> V3 sans perte.
        for column, definition in (
            (
                "device_epoch",
                "TEXT NOT NULL DEFAULT ''",
            ),
            (
                "epoch_generation",
                "INTEGER NOT NULL DEFAULT 0",
            ),
            (
                "boot_counter",
                "INTEGER NOT NULL DEFAULT 0",
            ),
        ):
            _add_column_if_missing(
                connection,
                table=(
                    "w3_pending_weight_state"
                ),
                column=column,
                definition=definition,
            )

        for column, definition in (
            (
                "device_id",
                "TEXT NOT NULL DEFAULT ''",
            ),
            (
                "device_epoch",
                "TEXT NOT NULL DEFAULT ''",
            ),
            (
                "epoch_generation",
                "INTEGER NOT NULL DEFAULT 0",
            ),
            (
                "boot_counter",
                "INTEGER NOT NULL DEFAULT 0",
            ),
        ):
            _add_column_if_missing(
                connection,
                table=(
                    "w3_weight_event_receipts"
                ),
                column=column,
                definition=definition,
            )

        connection.commit()


class DeviceHelloInput(BaseModel):
    device_id: str = Field(
        min_length=1,
        max_length=128,
    )
    device_epoch: str = Field(
        min_length=8,
        max_length=64,
    )
    boot_counter: int = Field(
        ge=0,
    )


class OfflineWeightInput(BaseModel):
    spool_id: int = Field(
        gt=0,
    )

    gross_weight_g: float = Field(
        ge=0,
        le=100000,
    )

    device_id: str = Field(
        min_length=1,
        max_length=128,
    )

    device_epoch: str = Field(
        min_length=8,
        max_length=64,
    )

    boot_counter: int = Field(
        ge=0,
    )

    source_seq: int = Field(
        ge=0,
    )

    event_id: str = Field(
        min_length=1,
        max_length=200,
    )

    uid: str | None = Field(
        default=None,
        max_length=64,
    )

    tare_weight_g: float | None = Field(
        default=None,
        ge=0,
        le=10000,
    )

    measured_at: str | None = None


class TareAssignmentInput(BaseModel):
    profile_id: int | None = Field(
        default=None,
        gt=0,
    )

    effective_tare_g: float = Field(
        ge=0,
        le=10000,
    )

    source: str = Field(
        default="manual",
        min_length=1,
        max_length=32,
    )


class TareProfileInput(BaseModel):
    brand: str = Field(
        min_length=1,
        max_length=100,
    )

    spool_type: str = Field(
        min_length=1,
        max_length=100,
    )

    default_tare_g: float = Field(
        ge=0,
        le=10000,
    )

    notes: str | None = Field(
        default=None,
        max_length=500,
    )


def _clean_epoch(
    value: str,
) -> str:
    epoch = value.strip()

    if not _EPOCH_RE.fullmatch(
        epoch
    ):
        raise ValueError(
            "device_epoch invalide"
        )

    return epoch


def _epoch_state(
    connection: sqlite3.Connection,
    device_id: str,
) -> sqlite3.Row | None:
    return connection.execute(
        """
        SELECT
            device_id,
            current_epoch,
            current_generation,
            last_boot_counter,
            updated_at
        FROM w3_device_epoch_state
        WHERE device_id=?
        """,
        (device_id,),
    ).fetchone()


def _epoch_history(
    connection: sqlite3.Connection,
    *,
    device_id: str,
    device_epoch: str,
) -> sqlite3.Row | None:
    return connection.execute(
        """
        SELECT
            device_id,
            device_epoch,
            generation,
            status,
            first_seen_at,
            last_seen_at
        FROM w3_device_epoch_history
        WHERE device_id=?
          AND device_epoch=?
        """,
        (
            device_id,
            device_epoch,
        ),
    ).fetchone()


def _register_first_epoch(
    connection: sqlite3.Connection,
    *,
    device_id: str,
    device_epoch: str,
    boot_counter: int,
) -> int:
    now = _utc_now()
    generation = 1

    connection.execute(
        """
        INSERT INTO w3_device_epoch_state (
            device_id,
            current_epoch,
            current_generation,
            last_boot_counter,
            updated_at
        )
        VALUES (?, ?, ?, ?, ?)
        """,
        (
            device_id,
            device_epoch,
            generation,
            boot_counter,
            now,
        ),
    )

    connection.execute(
        """
        INSERT INTO w3_device_epoch_history (
            device_id,
            device_epoch,
            generation,
            status,
            first_seen_at,
            last_seen_at
        )
        VALUES (?, ?, ?, 'active', ?, ?)
        """,
        (
            device_id,
            device_epoch,
            generation,
            now,
            now,
        ),
    )

    return generation


def _rotate_epoch(
    connection: sqlite3.Connection,
    *,
    device_id: str,
    old_epoch: str,
    old_generation: int,
    new_epoch: str,
    boot_counter: int,
) -> int:
    now = _utc_now()
    new_generation = (
        old_generation + 1
    )

    connection.execute(
        """
        UPDATE w3_device_epoch_history
        SET
            status='retired',
            last_seen_at=?
        WHERE device_id=?
          AND device_epoch=?
        """,
        (
            now,
            device_id,
            old_epoch,
        ),
    )

    connection.execute(
        """
        INSERT INTO w3_device_epoch_history (
            device_id,
            device_epoch,
            generation,
            status,
            first_seen_at,
            last_seen_at
        )
        VALUES (?, ?, ?, 'active', ?, ?)
        """,
        (
            device_id,
            new_epoch,
            new_generation,
            now,
            now,
        ),
    )

    connection.execute(
        """
        UPDATE w3_device_epoch_state
        SET
            current_epoch=?,
            current_generation=?,
            last_boot_counter=?,
            updated_at=?
        WHERE device_id=?
        """,
        (
            new_epoch,
            new_generation,
            boot_counter,
            now,
            device_id,
        ),
    )

    return new_generation


@router.post(
    "/api/offline-weight/device-hello"
)
async def device_hello(
    payload: DeviceHelloInput,
) -> dict[str, Any]:
    """
    Seul ce endpoint peut promouvoir
    un nouvel epoch.

    Un paquet de mesure ne peut JAMAIS
    auto-enregistrer un epoch inconnu.
    """
    ensure_schema()

    try:
        epoch = _clean_epoch(
            payload.device_epoch
        )
    except ValueError:
        return {
            "status": "invalid_epoch",
            "accepted": False,
        }

    with _db() as connection:
        state = _epoch_state(
            connection,
            payload.device_id,
        )

        history = _epoch_history(
            connection,
            device_id=payload.device_id,
            device_epoch=epoch,
        )

        if state is None:
            if (
                history is not None
                and history["status"]
                == "retired"
            ):
                return {
                    "status": (
                        "retired_epoch"
                    ),
                    "accepted": False,
                    "device_id": (
                        payload.device_id
                    ),
                    "device_epoch": epoch,
                }

            generation = (
                _register_first_epoch(
                    connection,
                    device_id=(
                        payload.device_id
                    ),
                    device_epoch=epoch,
                    boot_counter=(
                        payload.boot_counter
                    ),
                )
            )

            connection.commit()

            return {
                "status": "registered",
                "accepted": True,
                "device_id": (
                    payload.device_id
                ),
                "device_epoch": epoch,
                "epoch_generation": (
                    generation
                ),
                "boot_counter": (
                    payload.boot_counter
                ),
            }

        current_epoch = str(
            state["current_epoch"]
        )

        current_generation = int(
            state["current_generation"]
        )

        last_boot = int(
            state["last_boot_counter"]
        )

        if epoch == current_epoch:
            if (
                payload.boot_counter
                < last_boot
            ):
                return {
                    "status": (
                        "boot_counter_regression"
                    ),
                    "accepted": False,
                    "device_id": (
                        payload.device_id
                    ),
                    "device_epoch": epoch,
                    "epoch_generation": (
                        current_generation
                    ),
                    "received_boot_counter": (
                        payload.boot_counter
                    ),
                    "current_boot_counter": (
                        last_boot
                    ),
                }

            now = _utc_now()

            connection.execute(
                """
                UPDATE w3_device_epoch_state
                SET
                    last_boot_counter=?,
                    updated_at=?
                WHERE device_id=?
                """,
                (
                    payload.boot_counter,
                    now,
                    payload.device_id,
                ),
            )

            connection.execute(
                """
                UPDATE w3_device_epoch_history
                SET last_seen_at=?
                WHERE device_id=?
                  AND device_epoch=?
                """,
                (
                    now,
                    payload.device_id,
                    epoch,
                ),
            )

            connection.commit()

            return {
                "status": "ok",
                "accepted": True,
                "device_id": (
                    payload.device_id
                ),
                "device_epoch": epoch,
                "epoch_generation": (
                    current_generation
                ),
                "boot_counter": (
                    payload.boot_counter
                ),
            }

        # Epoch différent.
        # S'il a déjà existé, il est ancien:
        # on interdit sa résurrection.
        if history is not None:
            return {
                "status": "retired_epoch",
                "accepted": False,
                "device_id": (
                    payload.device_id
                ),
                "device_epoch": epoch,
                "epoch_generation": int(
                    history["generation"]
                ),
                "current_epoch": (
                    current_epoch
                ),
                "current_generation": (
                    current_generation
                ),
            }

        new_generation = _rotate_epoch(
            connection,
            device_id=payload.device_id,
            old_epoch=current_epoch,
            old_generation=(
                current_generation
            ),
            new_epoch=epoch,
            boot_counter=(
                payload.boot_counter
            ),
        )

        connection.commit()

        return {
            "status": "rotated",
            "accepted": True,
            "device_id": payload.device_id,
            "device_epoch": epoch,
            "epoch_generation": (
                new_generation
            ),
            "boot_counter": (
                payload.boot_counter
            ),
            "previous_epoch": (
                current_epoch
            ),
            "previous_generation": (
                current_generation
            ),
        }



@router.post(
    "/api/offline-weight/device-heartbeat"
)
async def device_heartbeat(
    payload: DeviceHelloInput,
) -> dict[str, Any]:
    """
    Heartbeat leger du C6.

    Il ne cree aucun device, ne change aucun epoch
    et ne peut pas annoncer un nouveau boot.
    Un vrai device-hello reste obligatoire apres boot.
    """
    ensure_schema()

    try:
        epoch = _clean_epoch(
            payload.device_epoch
        )
    except ValueError:
        return {
            "status": "invalid_epoch",
            "accepted": False,
            "hello_required": True,
        }

    with _db() as connection:
        state = _epoch_state(
            connection,
            payload.device_id,
        )

        if state is None:
            return {
                "status": "device_not_registered",
                "accepted": False,
                "hello_required": True,
                "device_id": payload.device_id,
            }

        current_epoch = str(
            state["current_epoch"]
        )
        current_generation = int(
            state["current_generation"]
        )
        last_boot = int(
            state["last_boot_counter"]
        )

        if epoch != current_epoch:
            return {
                "status": "epoch_mismatch",
                "accepted": False,
                "hello_required": True,
                "device_id": payload.device_id,
                "device_epoch": epoch,
                "current_epoch": current_epoch,
                "epoch_generation": current_generation,
            }

        if payload.boot_counter != last_boot:
            return {
                "status": "boot_counter_mismatch",
                "accepted": False,
                "hello_required": True,
                "device_id": payload.device_id,
                "device_epoch": epoch,
                "epoch_generation": current_generation,
                "received_boot_counter": payload.boot_counter,
                "current_boot_counter": last_boot,
            }

        now = _utc_now()

        connection.execute(
            """
            UPDATE w3_device_epoch_state
            SET updated_at=?
            WHERE device_id=?
            """,
            (
                now,
                payload.device_id,
            ),
        )

        connection.execute(
            """
            UPDATE w3_device_epoch_history
            SET last_seen_at=?
            WHERE device_id=?
              AND device_epoch=?
            """,
            (
                now,
                payload.device_id,
                epoch,
            ),
        )

        connection.commit()

    return {
        "status": "ok",
        "accepted": True,
        "hello_required": False,
        "device_id": payload.device_id,
        "device_epoch": epoch,
        "epoch_generation": current_generation,
        "boot_counter": payload.boot_counter,
        "last_seen_at": now,
    }


@router.get(
    "/api/offline-weight/device-epoch/{device_id}"
)
async def device_epoch_status(
    device_id: str,
) -> dict[str, Any]:
    ensure_schema()

    with _db() as connection:
        state = _epoch_state(
            connection,
            device_id,
        )

        history = connection.execute(
            """
            SELECT
                device_epoch,
                generation,
                status,
                first_seen_at,
                last_seen_at
            FROM w3_device_epoch_history
            WHERE device_id=?
            ORDER BY generation
            """,
            (device_id,),
        ).fetchall()

    return {
        "device_id": device_id,
        "state": (
            dict(state)
            if state is not None
            else None
        ),
        "history": [
            dict(row)
            for row in history
        ],
    }


@router.get(
    "/api/offline-weight/status"
)
async def offline_weight_status() -> dict[str, Any]:
    ensure_schema()

    with _db() as connection:
        pending = connection.execute(
            """
            SELECT COUNT(*)
            FROM w3_pending_weight_state
            WHERE sync_status != 'synced'
            """
        ).fetchone()[0]

        profiles = connection.execute(
            """
            SELECT COUNT(*)
            FROM w3_spool_tare_profiles
            WHERE active=1
            """
        ).fetchone()[0]

        devices = connection.execute(
            """
            SELECT COUNT(*)
            FROM w3_device_epoch_state
            """
        ).fetchone()[0]

    return {
        "ok": True,
        "mode": (
            "storage_only_v4_syncsafe"
        ),
        "protocol_version": 4,
        "ordering": (
            "epoch_generation"
            "+boot_counter"
            "+source_seq"
        ),
        "device_hello_required": True,
        "bridge_ack_contract": True,
        "uid_cache_revision": _v4_uid_cache_revision(),
        "uid_cache_entries": _v4_uid_cache_count(),
        "bambuddy_writes_enabled": (
            False
        ),
        "pending_spools": pending,
        "tare_profiles": profiles,
        "registered_devices": devices,
    }


@router.post(
    "/api/offline-weight/ingest"
)
async def offline_weight_ingest(
    payload: OfflineWeightInput,
) -> dict[str, Any]:
    """
    V3 EpochSafe — stockage seulement.
    Aucune écriture Bambuddy.

    L'epoch DOIT avoir été enregistré
    auparavant par device-hello.
    """
    ensure_schema()

    try:
        epoch = _clean_epoch(
            payload.device_epoch
        )
    except ValueError:
        return {
            "status": "invalid_epoch",
            "stored": False,
        }

    measured_at = (
        payload.measured_at
        or _utc_now()
    )

    with _db() as connection:
        # Un retry d'un événement déjà connu
        # doit être ACKé même si son epoch
        # a été retiré depuis.
        duplicate = connection.execute(
            """
            SELECT 1
            FROM w3_weight_event_receipts
            WHERE event_id=?
            """,
            (payload.event_id,),
        ).fetchone()

        if duplicate is not None:
            return {
                "status": "duplicate_ack",
                "spool_id": (
                    payload.spool_id
                ),
                "device_id": (
                    payload.device_id
                ),
                "device_epoch": epoch,
                "boot_counter": (
                    payload.boot_counter
                ),
                "source_seq": (
                    payload.source_seq
                ),
                "stored": False,
            }

        state = _epoch_state(
            connection,
            payload.device_id,
        )

        if state is None:
            return {
                "status": (
                    "device_not_registered"
                ),
                "device_id": (
                    payload.device_id
                ),
                "stored": False,
            }

        current_epoch = str(
            state["current_epoch"]
        )
        current_generation = int(
            state["current_generation"]
        )

        if epoch != current_epoch:
            history = _epoch_history(
                connection,
                device_id=(
                    payload.device_id
                ),
                device_epoch=epoch,
            )

            return {
                "status": (
                    "retired_epoch"
                    if history is not None
                    else "epoch_not_registered"
                ),
                "device_id": (
                    payload.device_id
                ),
                "device_epoch": epoch,
                "current_epoch": (
                    current_epoch
                ),
                "current_generation": (
                    current_generation
                ),
                "stored": False,
            }

        generation = (
            current_generation
        )

        current = connection.execute(
            """
            SELECT
                device_id,
                device_epoch,
                epoch_generation,
                boot_counter,
                source_seq,
                measurement_count
            FROM w3_pending_weight_state
            WHERE spool_id=?
            """,
            (payload.spool_id,),
        ).fetchone()

        connection.execute(
            """
            INSERT INTO w3_weight_event_receipts (
                event_id,
                spool_id,
                device_id,
                device_epoch,
                epoch_generation,
                boot_counter,
                source_seq,
                received_at
            )
            VALUES (?, ?, ?, ?, ?, ?, ?, ?)
            """,
            (
                payload.event_id,
                payload.spool_id,
                payload.device_id,
                epoch,
                generation,
                payload.boot_counter,
                payload.source_seq,
                _utc_now(),
            ),
        )

        if current is not None:
            current_key = (
                int(
                    current[
                        "epoch_generation"
                    ]
                ),
                int(
                    current[
                        "boot_counter"
                    ]
                ),
                int(
                    current[
                        "source_seq"
                    ]
                ),
            )

            incoming_key = (
                generation,
                payload.boot_counter,
                payload.source_seq,
            )

            if (
                incoming_key
                <= current_key
            ):
                connection.commit()

                return {
                    "status": (
                        "stale_ignored"
                    ),
                    "spool_id": (
                        payload.spool_id
                    ),
                    "device_id": (
                        payload.device_id
                    ),
                    "device_epoch": epoch,
                    "epoch_generation": (
                        generation
                    ),
                    "boot_counter": (
                        payload.boot_counter
                    ),
                    "source_seq": (
                        payload.source_seq
                    ),
                    "stored": False,
                    "current_key": {
                        "epoch_generation": (
                            current_key[0]
                        ),
                        "boot_counter": (
                            current_key[1]
                        ),
                        "source_seq": (
                            current_key[2]
                        ),
                    },
                }

        count = (
            int(
                current[
                    "measurement_count"
                ]
            )
            + 1
            if current is not None
            else 1
        )

        tare = (
            payload.tare_weight_g
        )

        if tare is None:
            assignment = connection.execute(
                """
                SELECT effective_tare_g
                FROM w3_spool_tare_assignments
                WHERE spool_id=?
                """,
                (payload.spool_id,),
            ).fetchone()

            if assignment is not None:
                tare = float(
                    assignment[
                        "effective_tare_g"
                    ]
                )

        connection.execute(
            """
            INSERT INTO w3_pending_weight_state (
                spool_id,
                device_id,
                uid,
                gross_weight_g,
                tare_weight_g,
                device_epoch,
                epoch_generation,
                boot_counter,
                source_seq,
                event_id,
                measured_at,
                measurement_count,
                sync_status,
                last_error
            )
            VALUES (
                ?, ?, ?, ?, ?, ?, ?, ?,
                ?, ?, ?, ?, 'pending', NULL
            )
            ON CONFLICT(spool_id) DO UPDATE SET
                device_id=excluded.device_id,
                uid=excluded.uid,
                gross_weight_g=excluded.gross_weight_g,
                tare_weight_g=excluded.tare_weight_g,
                device_epoch=excluded.device_epoch,
                epoch_generation=excluded.epoch_generation,
                boot_counter=excluded.boot_counter,
                source_seq=excluded.source_seq,
                event_id=excluded.event_id,
                measured_at=excluded.measured_at,
                measurement_count=excluded.measurement_count,
                sync_status='pending',
                last_error=NULL,
                synced_at=NULL
            """,
            (
                payload.spool_id,
                payload.device_id,
                payload.uid,
                payload.gross_weight_g,
                tare,
                epoch,
                generation,
                payload.boot_counter,
                payload.source_seq,
                payload.event_id,
                measured_at,
                count,
            ),
        )

        connection.commit()

    return {
        "status": "accepted",
        "spool_id": payload.spool_id,
        "device_id": payload.device_id,
        "device_epoch": epoch,
        "epoch_generation": generation,
        "boot_counter": (
            payload.boot_counter
        ),
        "source_seq": (
            payload.source_seq
        ),
        "measurement_count": count,
        "gross_weight_g": (
            payload.gross_weight_g
        ),
        "tare_weight_g": tare,
        "stored": True,
        "bambuddy_written": False,
    }


@router.get(
    "/api/offline-weight/pending"
)
async def offline_weight_pending() -> dict[str, Any]:
    ensure_schema()

    with _db() as connection:
        rows = connection.execute(
            """
            SELECT
                spool_id,
                device_id,
                uid,
                gross_weight_g,
                tare_weight_g,
                device_epoch,
                epoch_generation,
                boot_counter,
                source_seq,
                event_id,
                measured_at,
                measurement_count,
                sync_status,
                last_error
            FROM w3_pending_weight_state
            WHERE sync_status != 'synced'
            ORDER BY spool_id
            """
        ).fetchall()

    return {
        "pending": [
            dict(row)
            for row in rows
        ],
        "count": len(rows),
        "protocol_version": 4,
        "bambuddy_writes_enabled": (
            False
        ),
    }


@router.post(
    "/api/offline-weight/tare-profiles"
)
async def create_tare_profile(
    payload: TareProfileInput,
) -> dict[str, Any]:
    ensure_schema()

    with _db() as connection:
        cursor = connection.execute(
            """
            INSERT INTO w3_spool_tare_profiles (
                brand,
                spool_type,
                default_tare_g,
                notes,
                active
            )
            VALUES (?, ?, ?, ?, 1)
            ON CONFLICT(brand, spool_type)
            DO UPDATE SET
                default_tare_g=excluded.default_tare_g,
                notes=excluded.notes,
                active=1
            RETURNING id
            """,
            (
                payload.brand.strip(),
                payload.spool_type.strip(),
                payload.default_tare_g,
                payload.notes,
            ),
        )

        profile_id = int(
            cursor.fetchone()[0]
        )
        connection.commit()

    return {
        "status": "ok",
        "profile_id": profile_id,
    }


@router.get(
    "/api/offline-weight/tare-profiles"
)
async def list_tare_profiles() -> dict[str, Any]:
    ensure_schema()

    with _db() as connection:
        rows = connection.execute(
            """
            SELECT
                id,
                brand,
                spool_type,
                default_tare_g,
                notes
            FROM w3_spool_tare_profiles
            WHERE active=1
            ORDER BY
                brand COLLATE NOCASE,
                spool_type COLLATE NOCASE
            """
        ).fetchall()

    return {
        "profiles": [
            dict(row)
            for row in rows
        ],
    }


@router.put(
    "/api/offline-weight/tare/{spool_id}"
)
async def set_tare_assignment(
    spool_id: int,
    payload: TareAssignmentInput,
) -> dict[str, Any]:
    ensure_schema()

    if spool_id <= 0:
        return {
            "status": "error",
            "detail": (
                "spool_id must be > 0"
            ),
        }

    with _db() as connection:
        connection.execute(
            """
            INSERT INTO w3_spool_tare_assignments (
                spool_id,
                profile_id,
                effective_tare_g,
                source,
                updated_at
            )
            VALUES (?, ?, ?, ?, ?)
            ON CONFLICT(spool_id) DO UPDATE SET
                profile_id=excluded.profile_id,
                effective_tare_g=excluded.effective_tare_g,
                source=excluded.source,
                updated_at=excluded.updated_at
            """,
            (
                spool_id,
                payload.profile_id,
                payload.effective_tare_g,
                payload.source,
                _utc_now(),
            ),
        )

        connection.commit()

    return {
        "status": "ok",
        "spool_id": spool_id,
        "profile_id": (
            payload.profile_id
        ),
        "effective_tare_g": (
            payload.effective_tare_g
        ),
        "source": payload.source,
    }


@router.get(
    "/api/offline-weight/tare/{spool_id}"
)
async def get_tare_assignment(
    spool_id: int,
) -> dict[str, Any]:
    ensure_schema()

    with _db() as connection:
        row = connection.execute(
            """
            SELECT
                a.spool_id,
                a.profile_id,
                a.effective_tare_g,
                a.source,
                a.updated_at,
                p.brand,
                p.spool_type,
                p.default_tare_g
            FROM w3_spool_tare_assignments a
            LEFT JOIN w3_spool_tare_profiles p
              ON p.id=a.profile_id
            WHERE a.spool_id=?
            """,
            (spool_id,),
        ).fetchone()

    return {
        "assignment": (
            dict(row)
            if row is not None
            else None
        ),
    }


# ============================================================================
# WYLYN3D_OFFLINE_V4_SYNCSAFE
# Durable Bridge ACK contract + incremental UID -> spool cache.
# ============================================================================


class V4UIDCacheLinkInput(BaseModel):
    uid: str = Field(
        min_length=4,
        max_length=64,
    )
    spool_id: int = Field(
        gt=0,
    )
    side: str | None = Field(
        default=None,
        max_length=16,
    )
    source: str = Field(
        default="wylyn",
        min_length=1,
        max_length=32,
    )


_V4_UID_RE = re.compile(
    r"^[0-9A-F]{8,64}$"
)


def _v4_clean_uid(
    value: str,
) -> str:
    uid = (
        value.strip()
        .replace(":", "")
        .replace("-", "")
        .replace(" ", "")
        .upper()
    )

    if not _V4_UID_RE.fullmatch(uid):
        raise ValueError(
            "UID invalide"
        )

    return uid


def _v4_ensure_sync_schema() -> None:
    with _db() as connection:
        connection.executescript(
            """
            CREATE TABLE IF NOT EXISTS
            w3_uid_cache_meta (
                singleton INTEGER PRIMARY KEY
                    CHECK (singleton = 1),
                revision INTEGER NOT NULL
            );

            CREATE TABLE IF NOT EXISTS
            w3_uid_spool_cache (
                uid TEXT PRIMARY KEY,
                spool_id INTEGER NOT NULL,
                side TEXT,
                source TEXT NOT NULL,
                revision INTEGER NOT NULL,
                active INTEGER NOT NULL DEFAULT 1,
                updated_at TEXT NOT NULL
            );

            CREATE INDEX IF NOT EXISTS
            idx_w3_uid_spool_cache_revision
            ON w3_uid_spool_cache (
                revision
            );

            CREATE INDEX IF NOT EXISTS
            idx_w3_uid_spool_cache_spool
            ON w3_uid_spool_cache (
                spool_id
            );

            INSERT OR IGNORE INTO
            w3_uid_cache_meta (
                singleton,
                revision
            )
            VALUES (
                1,
                0
            );
            """
        )

        connection.commit()


def _v4_uid_cache_revision(
    connection: sqlite3.Connection | None = None,
) -> int:
    # Si une transaction SQLite est déjà ouverte, ne surtout pas
    # ouvrir une seconde connexion qui tenterait elle-même un write
    # de migration/INSERT OR IGNORE : risque de "database is locked".
    if connection is None:
        _v4_ensure_sync_schema()

    owns_connection = (
        connection is None
    )

    db = (
        connection
        if connection is not None
        else _db()
    )

    try:
        row = db.execute(
            """
            SELECT revision
            FROM w3_uid_cache_meta
            WHERE singleton=1
            """
        ).fetchone()

        return (
            int(row["revision"])
            if row is not None
            else 0
        )
    finally:
        if owns_connection:
            db.close()


def _v4_uid_cache_count() -> int:
    _v4_ensure_sync_schema()

    with _db() as connection:
        return int(
            connection.execute(
                """
                SELECT COUNT(*)
                FROM w3_uid_spool_cache
                WHERE active=1
                """
            ).fetchone()[0]
        )


def _v4_next_revision(
    connection: sqlite3.Connection,
) -> int:
    current = int(
        connection.execute(
            """
            SELECT revision
            FROM w3_uid_cache_meta
            WHERE singleton=1
            """
        ).fetchone()[0]
    )

    new_revision = current + 1

    connection.execute(
        """
        UPDATE w3_uid_cache_meta
        SET revision=?
        WHERE singleton=1
        """,
        (new_revision,),
    )

    return new_revision


def _v4_upsert_uid(
    connection: sqlite3.Connection,
    *,
    uid: str,
    spool_id: int,
    side: str | None,
    source: str,
) -> tuple[
    str,
    int,
]:
    current = connection.execute(
        """
        SELECT
            spool_id,
            side,
            source,
            active,
            revision
        FROM w3_uid_spool_cache
        WHERE uid=?
        """,
        (uid,),
    ).fetchone()

    clean_side = (
        side.strip().lower()
        if side
        else None
    )

    clean_source = (
        source.strip().lower()
    )

    if (
        current is not None
        and int(current["spool_id"])
            == spool_id
        and (
            current["side"]
            or None
        ) == clean_side
        and str(
            current["source"]
        ) == clean_source
        and int(
            current["active"]
        ) == 1
    ):
        return (
            "unchanged",
            int(
                current["revision"]
            ),
        )

    revision = _v4_next_revision(
        connection
    )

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
            spool_id=excluded.spool_id,
            side=excluded.side,
            source=excluded.source,
            revision=excluded.revision,
            active=1,
            updated_at=excluded.updated_at
        """,
        (
            uid,
            spool_id,
            clean_side,
            clean_source,
            revision,
            _utc_now(),
        ),
    )

    return (
        "updated",
        revision,
    )


# WYLYN3D_UID_CACHE_PAGING_V4_2
_V4_UID_CACHE_PAGE_LIMIT_DEFAULT = 100
_V4_UID_CACHE_PAGE_LIMIT_MAX = 500


def _v4_cache_changes(
    *,
    since_revision: int,
    limit: int | None = None,
) -> dict[str, Any]:
    """
    Retourne les changements UID depuis `since_revision`.

    Compatibilité :
    - limit=None : comportement V4/V4.1 historique, tous les deltas.
      Cela permet à un ancien C6 V1.3 de continuer à fonctionner.
    - limit=N : page bornée pour les C6 V1.4+.

    `page_end_revision` est la dernière révision réellement contenue
    dans cette page. Le C6 ne doit avancer sa révision locale qu'après
    avoir persisté toute la page.
    """
    _v4_ensure_sync_schema()

    clean_since = max(
        0,
        int(since_revision),
    )

    clean_limit: int | None = None

    if limit is not None:
        clean_limit = max(
            1,
            min(
                int(limit),
                _V4_UID_CACHE_PAGE_LIMIT_MAX,
            ),
        )

    with _db() as connection:
        current_revision = (
            _v4_uid_cache_revision(
                connection
            )
        )

        sql = """
            SELECT
                uid,
                spool_id,
                side,
                source,
                revision,
                active,
                updated_at
            FROM w3_uid_spool_cache
            WHERE revision > ?
            ORDER BY revision, uid
        """

        params: list[Any] = [
            clean_since,
        ]

        if clean_limit is not None:
            sql += " LIMIT ?"
            params.append(
                clean_limit
            )

        rows = connection.execute(
            sql,
            tuple(params),
        ).fetchall()

    page_end_revision = (
        int(rows[-1]["revision"])
        if rows
        else clean_since
    )

    has_more = (
        page_end_revision
        < current_revision
    )

    return {
        "current_revision": (
            current_revision
        ),
        "since_revision": (
            clean_since
        ),
        "page_end_revision": (
            page_end_revision
        ),
        "has_more": has_more,
        "limit": clean_limit,
        "returned_count": len(rows),
        "changes": [
            {
                **dict(row),
                "active": bool(
                    row["active"]
                ),
            }
            for row in rows
        ],
    }


@router.post(
    "/api/offline-weight/measure"
)
async def v4_measure(
    payload: OfflineWeightInput,
) -> dict[str, Any]:
    """
    Endpoint canonique C6 V4.

    Le C6 peut supprimer sa copie locale
    UNIQUEMENT quand `bridge_ack` vaut true.

    accepted      -> durable dans SQLite Bridge
    duplicate_ack -> déjà durable
    stale_ignored -> un état plus récent est déjà durable
    """
    result = await offline_weight_ingest(
        payload
    )

    status = str(
        result.get(
            "status",
            "",
        )
    )

    safe_to_drop = status in {
        "accepted",
        "duplicate_ack",
        "stale_ignored",
    }

    return {
        **result,
        "protocol_version": 4,
        "event_id": (
            payload.event_id
        ),
        "bridge_ack": (
            safe_to_drop
        ),
        "c6_disposition": (
            "drop_local"
            if safe_to_drop
            else "hold_local"
        ),
        "durability": (
            "bridge_sqlite"
            if safe_to_drop
            else "not_committed"
        ),
        "bambuddy_synced": False,
    }


@router.post(
    "/api/offline-weight/uid-cache/link"
)
async def v4_uid_cache_link(
    payload: V4UIDCacheLinkInput,
) -> dict[str, Any]:
    _v4_ensure_sync_schema()

    try:
        uid = _v4_clean_uid(
            payload.uid
        )
    except ValueError:
        return {
            "status": "invalid_uid",
            "updated": False,
        }

    with _db() as connection:
        status, revision = (
            _v4_upsert_uid(
                connection,
                uid=uid,
                spool_id=(
                    payload.spool_id
                ),
                side=payload.side,
                source=(
                    payload.source
                ),
            )
        )

        current_revision = (
            _v4_uid_cache_revision(
                connection
            )
        )

        connection.commit()

    return {
        "status": status,
        "uid": uid,
        "spool_id": (
            payload.spool_id
        ),
        "revision": revision,
        "current_revision": (
            current_revision
        ),
        "updated": (
            status == "updated"
        ),
    }


@router.delete(
    "/api/offline-weight/uid-cache/{uid}"
)
async def v4_uid_cache_unlink(
    uid: str,
) -> dict[str, Any]:
    _v4_ensure_sync_schema()

    try:
        clean_uid = (
            _v4_clean_uid(uid)
        )
    except ValueError:
        return {
            "status": "invalid_uid",
            "updated": False,
        }

    with _db() as connection:
        row = connection.execute(
            """
            SELECT
                spool_id,
                active,
                revision
            FROM w3_uid_spool_cache
            WHERE uid=?
            """,
            (clean_uid,),
        ).fetchone()

        if row is None:
            return {
                "status": "not_found",
                "uid": clean_uid,
                "updated": False,
                "current_revision": (
                    _v4_uid_cache_revision(
                        connection
                    )
                ),
            }

        if int(
            row["active"]
        ) == 0:
            return {
                "status": (
                    "already_unlinked"
                ),
                "uid": clean_uid,
                "updated": False,
                "revision": int(
                    row["revision"]
                ),
                "current_revision": (
                    _v4_uid_cache_revision(
                        connection
                    )
                ),
            }

        revision = _v4_next_revision(
            connection
        )

        connection.execute(
            """
            UPDATE w3_uid_spool_cache
            SET
                active=0,
                revision=?,
                updated_at=?
            WHERE uid=?
            """,
            (
                revision,
                _utc_now(),
                clean_uid,
            ),
        )

        connection.commit()

    return {
        "status": "unlinked",
        "uid": clean_uid,
        "revision": revision,
        "current_revision": (
            revision
        ),
        "updated": True,
    }


@router.get(
    "/api/offline-weight/uid-cache"
)
async def v4_uid_cache_get(
    since_revision: int = 0,
    limit: int | None = None,
) -> dict[str, Any]:
    if since_revision < 0:
        since_revision = 0

    return _v4_cache_changes(
        since_revision=(
            since_revision
        ),
        limit=limit,
    )


@router.post(
    "/api/offline-weight/uid-cache/rebuild-from-aliases"
)
async def v4_uid_cache_rebuild_from_aliases() -> dict[str, Any]:
    """
    Importe les mappings déjà connus par Wylyn
    depuis `tag_aliases`.

    Aucun appel Bambuddy.
    Aucune suppression automatique:
    ce rebuild est additif/sûr.
    """
    _v4_ensure_sync_schema()

    with _db() as connection:
        tables = {
            str(row[0])
            for row in connection.execute(
                """
                SELECT name
                FROM sqlite_master
                WHERE type='table'
                """
            ).fetchall()
        }

        if "tag_aliases" not in tables:
            return {
                "status": "no_alias_table",
                "imported": 0,
                "updated": 0,
                "unchanged": 0,
            }

        rows = connection.execute(
            """
            SELECT
                uid,
                spool_id,
                side
            FROM tag_aliases
            ORDER BY spool_id, side, uid
            """
        ).fetchall()

        updated = 0
        unchanged = 0

        for row in rows:
            try:
                uid = _v4_clean_uid(
                    str(
                        row["uid"]
                    )
                )
            except ValueError:
                continue

            status, _ = _v4_upsert_uid(
                connection,
                uid=uid,
                spool_id=int(
                    row["spool_id"]
                ),
                side=(
                    str(row["side"])
                    if row["side"]
                       is not None
                    else None
                ),
                source="tag_aliases",
            )

            if status == "updated":
                updated += 1
            else:
                unchanged += 1

        current_revision = (
            _v4_uid_cache_revision(
                connection
            )
        )

        connection.commit()

    return {
        "status": "ok",
        "imported": (
            updated + unchanged
        ),
        "updated": updated,
        "unchanged": unchanged,
        "current_revision": (
            current_revision
        ),
    }


@router.get(
    "/api/offline-weight/sync-bootstrap/{device_id}"
)
async def v4_sync_bootstrap(
    device_id: str,
    uid_cache_revision: int = 0,
    uid_cache_limit: int | None = None,
) -> dict[str, Any]:
    """
    Appelé par le C6 après device-hello.

    Retourne les deltas UID à appliquer
    au cache local persistant.
    """
    ensure_schema()
    _v4_ensure_sync_schema()

    with _db() as connection:
        state = _epoch_state(
            connection,
            device_id,
        )

    if state is None:
        return {
            "status": (
                "device_not_registered"
            ),
            "device_id": device_id,
            "protocol_version": 4,
        }

    changes = _v4_cache_changes(
        since_revision=max(
            0,
            uid_cache_revision,
        ),
        limit=uid_cache_limit,
    )

    return {
        "status": "ok",
        "protocol_version": 4,
        "device_id": device_id,
        "current_epoch": str(
            state["current_epoch"]
        ),
        "current_generation": int(
            state[
                "current_generation"
            ]
        ),
        "uid_cache": changes,
        "weight_endpoint": (
            "/api/offline-weight/measure"
        ),
        "bridge_ack_contract": True,
    }



_C6_ONLINE_THRESHOLD_SECONDS = 20


def _v4_controller_live_state(
    connection: sqlite3.Connection,
) -> dict[str, Any]:
    row = connection.execute(
        """
        SELECT
            device_id,
            current_epoch,
            current_generation,
            last_boot_counter,
            updated_at
        FROM w3_device_epoch_state
        ORDER BY
            CASE
                WHEN device_id='wylyn3d-c6'
                THEN 0
                ELSE 1
            END,
            updated_at DESC
        LIMIT 1
        """
    ).fetchone()

    if row is None:
        return {
            "registered": False,
            "online": False,
            "last_seen_age_s": -1,
            "boot_counter": -1,
            "epoch_generation": -1,
            "online_threshold_s": (
                _C6_ONLINE_THRESHOLD_SECONDS
            ),
        }

    last_seen_at = str(
        row["updated_at"]
    )

    try:
        last_dt = datetime.fromisoformat(
            last_seen_at
        )

        if last_dt.tzinfo is None:
            last_dt = last_dt.replace(
                tzinfo=timezone.utc
            )

        age_s = max(
            0,
            int(
                (
                    datetime.now(timezone.utc)
                    - last_dt.astimezone(
                        timezone.utc
                    )
                ).total_seconds()
            ),
        )
    except Exception:
        age_s = -1

    return {
        "registered": True,
        "online": (
            age_s >= 0
            and age_s
            <= _C6_ONLINE_THRESHOLD_SECONDS
        ),
        "last_seen_age_s": age_s,
        "boot_counter": int(
            row["last_boot_counter"]
        ),
        "epoch_generation": int(
            row["current_generation"]
        ),
        "online_threshold_s": (
            _C6_ONLINE_THRESHOLD_SECONDS
        ),
    }


@router.get(
    "/api/offline-weight/sync-status"
)
async def v4_sync_status() -> dict[str, Any]:
    ensure_schema()
    _v4_ensure_sync_schema()

    with _db() as connection:
        pending = int(
            connection.execute(
                """
                SELECT COUNT(*)
                FROM w3_pending_weight_state
                WHERE sync_status != 'synced'
                """
            ).fetchone()[0]
        )

        devices = int(
            connection.execute(
                """
                SELECT COUNT(*)
                FROM w3_device_epoch_state
                """
            ).fetchone()[0]
        )

        controller = (
            _v4_controller_live_state(
                connection
            )
        )

    return {
        "ok": True,
        "protocol_version": 4,
        "pending_weight_states": pending,
        "registered_devices": devices,
        "uid_cache_revision": (
            _v4_uid_cache_revision()
        ),
        "uid_cache_entries": (
            _v4_uid_cache_count()
        ),
        "uid_cache_paging_enabled": True,
        "uid_cache_page_limit_default": (
            _V4_UID_CACHE_PAGE_LIMIT_DEFAULT
        ),
        "uid_cache_page_limit_max": (
            _V4_UID_CACHE_PAGE_LIMIT_MAX
        ),
        "bambuddy_writes_enabled": False,
        "device_heartbeat_enabled": True,
        "controller_c6_registered": (
            controller["registered"]
        ),
        "controller_c6_online": (
            controller["online"]
        ),
        "controller_c6_last_seen_age_s": (
            controller["last_seen_age_s"]
        ),
        "controller_c6_boot_counter": (
            controller["boot_counter"]
        ),
        "controller_c6_epoch_generation": (
            controller["epoch_generation"]
        ),
        "controller_c6_online_threshold_s": (
            controller["online_threshold_s"]
        ),
    }


ensure_schema()
_v4_ensure_sync_schema()

# ============================================================================
# WYLYN3D_PRINT_HISTORY_READONLY_V1_0_1
# WYLYN3D_PRINT_HISTORY_AMS_PREFLIGHT_V2_READONLY
# WYLYN3D_PRINT_HISTORY_AMS_PREFLIGHT_V2_0_1_READONLY
# WYLYN3D_PRINT_HISTORY_AMS_EXACT_PROFILE_V2_1_READONLY
# WYLYN3D_PRINT_HISTORY_MANUAL_FILAMENT_CHOICE_V2_2_READONLY
# WYLYN3D_PRINT_HISTORY_END_SPOOL_POOL_V2_3_READONLY
# WYLYN3D_PRINT_HISTORY_NATIVE_AMS_BACKUP_V2_4_READONLY
# ============================================================================
# Lecture seule des donnees metier Bambuddy.
# Exception technique : un POST /api/v1/printers/camera/stream-token peut etre
# utilise uniquement pour obtenir le jeton requis par les miniatures.
# Aucun POST queue/print/archive et aucune mutation metier.
# ============================================================================

_HISTORY_CONFIG_PATH = Path(os.getenv("WYLYN_CONFIG", "/config/config.json"))

_HISTORY_STREAM_TOKEN: str | None = None
_HISTORY_STREAM_TOKEN_LOCK = asyncio.Lock()


def _history_config() -> tuple[str, str, int]:
    try:
        data = json.loads(_HISTORY_CONFIG_PATH.read_text(encoding="utf-8"))
    except Exception as exc:
        raise HTTPException(500, "Configuration Bambuddy indisponible pour l'historique.") from exc

    base = str(data.get("bambuddy_url", "")).rstrip("/")
    key = str(data.get("api_key", "")).strip()
    try:
        printer_id = int(data.get("printer_id", 0))
    except (TypeError, ValueError):
        printer_id = 0

    if not base or not key:
        raise HTTPException(500, "bambuddy_url/api_key absents de la configuration.")
    return base, key, printer_id


def _history_headers() -> dict[str, str]:
    _, key, _ = _history_config()
    return {"X-API-Key": key, "Accept": "application/json"}


async def _history_get_json(path: str, *, params: dict[str, Any] | None = None) -> Any:
    base, _, _ = _history_config()
    try:
        async with httpx.AsyncClient(timeout=10.0) as client:
            response = await client.get(f"{base}{path}", headers=_history_headers(), params=params)
    except httpx.HTTPError as exc:
        raise HTTPException(502, "Bambuddy inaccessible pour l'historique.") from exc

    if response.status_code == 404:
        raise HTTPException(404, "Archive introuvable.")
    if response.status_code >= 400:
        raise HTTPException(502, f"Bambuddy a refusé la lecture (HTTP {response.status_code}).")
    if not response.content:
        return None
    try:
        return response.json()
    except ValueError as exc:
        raise HTTPException(502, "Réponse Bambuddy non JSON.") from exc


async def _history_stream_token(*, force_refresh: bool = False) -> str:
    global _HISTORY_STREAM_TOKEN

    async with _HISTORY_STREAM_TOKEN_LOCK:
        if _HISTORY_STREAM_TOKEN and not force_refresh:
            return _HISTORY_STREAM_TOKEN

        base, _, _ = _history_config()
        try:
            async with httpx.AsyncClient(timeout=10.0) as client:
                response = await client.post(
                    f"{base}/api/v1/printers/camera/stream-token",
                    headers=_history_headers(),
                )
        except httpx.HTTPError as exc:
            raise HTTPException(502, "Jeton miniature Bambuddy inaccessible.") from exc

        if response.status_code >= 400:
            raise HTTPException(
                502,
                f"Bambuddy a refusé le jeton miniature (HTTP {response.status_code}).",
            )

        try:
            payload = response.json()
        except ValueError as exc:
            raise HTTPException(502, "Réponse jeton miniature Bambuddy non JSON.") from exc

        token = str(payload.get("token") or "").strip() if isinstance(payload, dict) else ""
        if not token:
            raise HTTPException(502, "Jeton miniature Bambuddy absent.")

        _HISTORY_STREAM_TOKEN = token
        return token


async def _history_get_bytes(path: str) -> tuple[bytes, str]:
    base, _, _ = _history_config()

    async def fetch(token: str) -> httpx.Response:
        async with httpx.AsyncClient(timeout=10.0) as client:
            return await client.get(
                f"{base}{path}",
                headers=_history_headers(),
                params={"token": token},
            )

    try:
        token = await _history_stream_token()
        response = await fetch(token)

        if response.status_code in (401, 403):
            token = await _history_stream_token(force_refresh=True)
            response = await fetch(token)
    except httpx.HTTPError as exc:
        raise HTTPException(502, "Miniature Bambuddy inaccessible.") from exc

    if response.status_code == 404:
        raise HTTPException(404, "Miniature introuvable.")
    if response.status_code >= 400:
        raise HTTPException(502, f"Bambuddy a refusé la miniature (HTTP {response.status_code}).")
    return response.content, response.headers.get("content-type", "image/png")


def _history_archive_card(archive: dict[str, Any]) -> dict[str, Any]:
    archive_id = int(archive.get("id") or 0)
    return {
        "id": archive_id,
        "print_name": archive.get("print_name") or archive.get("filename") or f"Archive #{archive_id}",
        "filename": archive.get("filename"),
        "status": archive.get("status"),
        "printer_id": archive.get("printer_id"),
        "project_name": archive.get("project_name"),
        "print_time_seconds": archive.get("print_time_seconds"),
        "actual_time_seconds": archive.get("actual_time_seconds"),
        "filament_used_grams": archive.get("filament_used_grams"),
        "total_filament_actual_grams": archive.get("total_filament_actual_grams"),
        "filament_type": archive.get("filament_type"),
        "filament_color": archive.get("filament_color"),
        "layer_height": archive.get("layer_height"),
        "nozzle_diameter": archive.get("nozzle_diameter"),
        "bed_type": archive.get("bed_type"),
        "sliced_for_model": archive.get("sliced_for_model"),
        "plate_id": archive.get("plate_id"),
        "designer": archive.get("designer"),
        "is_favorite": bool(archive.get("is_favorite")),
        "run_count": int(archive.get("run_count") or 0),
        "successful_run_count": int(archive.get("successful_run_count") or 0),
        "failed_run_count": int(archive.get("failed_run_count") or 0),
        "last_run_at": archive.get("last_run_at"),
        "completed_at": archive.get("completed_at"),
        "created_at": archive.get("created_at"),
        "thumbnail_available": bool(archive.get("thumbnail_path")),
        "thumbnail_url": f"/api/prints/history/{archive_id}/thumbnail" if archive_id and archive.get("thumbnail_path") else None,
    }


def _history_model_key(value: Any) -> str:
    text = str(value or "").upper()
    for token in ("P1S", "P1P", "X1C", "X1E", "A1 MINI", "A1", "H2D", "H2C"):
        if token in text:
            return token.replace(" ", "")
    return re.sub(r"[^A-Z0-9]+", "", text)


def _history_plate_number(value: Any) -> int | None:
    if value is None or isinstance(value, bool):
        return None
    try:
        return int(value)
    except (TypeError, ValueError):
        return None


def _history_normalize_plates(payload: Any) -> list[dict[str, Any]]:
    if isinstance(payload, list):
        return [item for item in payload if isinstance(item, dict)]

    if isinstance(payload, dict):
        for key in ("plates", "items", "results", "data"):
            value = payload.get(key)
            if isinstance(value, list):
                return [item for item in value if isinstance(item, dict)]

    return []


def _history_find_plate_in_extra(value: Any) -> int | None:
    if isinstance(value, str):
        text = value.strip()
        if text.startswith("{") or text.startswith("["):
            try:
                value = json.loads(text)
            except Exception:
                return None
        else:
            return None

    if isinstance(value, dict):
        for key in ("plate_id", "plate_index", "plate_num", "plate_number"):
            if key in value:
                candidate = _history_plate_number(value.get(key))
                if candidate is not None:
                    return candidate

        for nested in value.values():
            candidate = _history_find_plate_in_extra(nested)
            if candidate is not None:
                return candidate

    if isinstance(value, list):
        for nested in value:
            candidate = _history_find_plate_in_extra(nested)
            if candidate is not None:
                return candidate

    return None


def _history_resolve_plate_id(
    archive: dict[str, Any],
    plates: list[dict[str, Any]],
) -> int | None:
    direct = _history_plate_number(archive.get("plate_id"))
    if direct is not None:
        return direct

    extra = _history_find_plate_in_extra(archive.get("extra_data"))
    if extra is not None:
        return extra

    # Bambuddy's ArchiveResponse may omit plate_id even though /plates knows it.
    # A single returned plate is unambiguous.
    if len(plates) == 1:
        plate = plates[0]
        for key in (
            "index",
            "plate_index",
            "plate_id",
            "id",
            "plate_num",
            "plate_number",
        ):
            candidate = _history_plate_number(plate.get(key))
            if candidate is not None:
                return candidate

    return None


@router.get("/api/prints/history")
async def history_list(q: str = "", favorites_only: bool = False, status: str = "", limit: int = 12, offset: int = 0) -> dict[str, Any]:
    clean_limit = max(1, min(int(limit), 50))
    clean_offset = max(0, int(offset))
    clean_q = str(q or "").strip()
    clean_status = str(status or "").strip()
    upstream_limit = min(500, max(100, clean_offset + clean_limit + 50))

    if clean_q:
        params: dict[str, Any] = {"q": clean_q, "limit": upstream_limit, "offset": 0}
        if clean_status:
            params["status"] = clean_status
        raw = await _history_get_json("/api/v1/archives/search", params=params)
    else:
        raw = await _history_get_json("/api/v1/archives/", params={"limit": upstream_limit, "offset": 0})

    archives = raw if isinstance(raw, list) else []
    filtered: list[dict[str, Any]] = []
    for archive in archives:
        if not isinstance(archive, dict):
            continue
        if clean_status and str(archive.get("status") or "").lower() != clean_status.lower():
            continue
        if favorites_only and not bool(archive.get("is_favorite")):
            continue
        filtered.append(_history_archive_card(archive))

    page = filtered[clean_offset:clean_offset + clean_limit]
    return {
        "status": "ok",
        "read_only": True,
        "items": page,
        "limit": clean_limit,
        "offset": clean_offset,
        "returned_count": len(page),
        "has_more": clean_offset + clean_limit < len(filtered),
        "filtered_total": len(filtered),
    }


@router.get("/api/prints/history/{archive_id}")
async def history_detail(archive_id: int) -> dict[str, Any]:
    archive = await _history_get_json(f"/api/v1/archives/{archive_id}")
    runs_raw = await _history_get_json(f"/api/v1/archives/{archive_id}/runs")

    try:
        plates_raw = await _history_get_json(f"/api/v1/archives/{archive_id}/plates")
    except HTTPException:
        plates_raw = []

    plates = _history_normalize_plates(plates_raw)

    if isinstance(runs_raw, dict):
        runs = runs_raw.get("items") or []
    elif isinstance(runs_raw, list):
        runs = runs_raw
    else:
        runs = []

    archive_dict = archive if isinstance(archive, dict) else {}
    resolved_plate_id = _history_resolve_plate_id(archive_dict, plates)

    return {
        "status": "ok",
        "read_only": True,
        "archive": archive,
        "card": _history_archive_card(archive_dict),
        "runs": runs,
        "plates": plates,
        "resolved_plate_id": resolved_plate_id,
    }


@router.get("/api/prints/history/{archive_id}/thumbnail")
async def history_thumbnail(archive_id: int) -> Response:
    payload, content_type = await _history_get_bytes(f"/api/v1/archives/{archive_id}/thumbnail")
    return Response(content=payload, media_type=content_type, headers={"Cache-Control": "private, max-age=3600"})



# WYLYN3D_HISTORY_EXACT_FILAMENT_HELPERS_V2_1
def _history_unwrap(value: Any) -> Any:
    if isinstance(value, dict):
        for key in ("data", "result"):
            nested = value.get(key)
            if isinstance(nested, (dict, list)):
                return nested
    return value


def _history_text(value: Any) -> str:
    return str(value or "").strip()


def _history_upper(value: Any) -> str:
    return _history_text(value).upper()


def _history_profile_id(value: Any) -> str:
    return re.sub(r"[^A-Z0-9_.:-]+", "", _history_upper(value))


def _history_color6(value: Any) -> str:
    raw = re.sub(r"[^0-9A-F]+", "", _history_upper(value))
    return f"#{raw[:6]}" if len(raw) >= 6 else ""


def _history_float(value: Any) -> float | None:
    try:
        return float(value)
    except (TypeError, ValueError):
        return None


def _history_live_ams_slots(
    status_payload: Any,
    remain_payload: Any,
    spools_payload: Any,
) -> list[dict[str, Any]]:
    status = _history_unwrap(status_payload)
    remain = _history_unwrap(remain_payload)
    spools_raw = _history_unwrap(spools_payload)

    if not isinstance(status, dict):
        status = {}

    if not isinstance(remain, dict):
        remain = {}

    remain_map = remain.get("inventory_remain_g", remain)
    if not isinstance(remain_map, dict):
        remain_map = {}

    if isinstance(spools_raw, dict):
        spools = (
            spools_raw.get("items")
            or spools_raw.get("spools")
            or spools_raw.get("results")
            or []
        )
    elif isinstance(spools_raw, list):
        spools = spools_raw
    else:
        spools = []

    spools = [
        item
        for item in spools
        if isinstance(item, dict)
    ]

    def useful_identifier(value: Any) -> str:
        text = _history_upper(value)
        if not text:
            return ""
        if set(text) <= {"0"}:
            return ""
        return text

    def find_spool(tray: dict[str, Any]) -> dict[str, Any] | None:
        tray_uuid = useful_identifier(tray.get("tray_uuid"))
        tag_uid = useful_identifier(tray.get("tag_uid"))

        if tray_uuid:
            for spool in spools:
                if useful_identifier(spool.get("tray_uuid")) == tray_uuid:
                    return spool

        if tag_uid:
            for spool in spools:
                if useful_identifier(spool.get("tag_uid")) == tag_uid:
                    return spool

        return None

    slots: list[dict[str, Any]] = []

    ams_units = status.get("ams")
    if not isinstance(ams_units, list):
        ams_units = []

    for ams in ams_units:
        if not isinstance(ams, dict):
            continue

        try:
            ams_id = int(ams.get("id"))
        except (TypeError, ValueError):
            continue

        trays = ams.get("tray")
        if not isinstance(trays, list):
            continue

        for tray in trays:
            if not isinstance(tray, dict):
                continue

            if tray.get("exists") is not True:
                continue

            try:
                tray_id = int(tray.get("id"))
            except (TypeError, ValueError):
                continue

            mapping_value = (
                ams_id
                if ams_id >= 128
                else ams_id * 4 + tray_id
            )

            remaining = remain_map.get(str(mapping_value))
            if remaining is None:
                remaining = remain_map.get(mapping_value)

            spool = find_spool(tray) or {}

            profile_id = _history_profile_id(
                tray.get("tray_info_idx")
                or spool.get("slicer_filament")
            )

            subtype = (
                _history_text(tray.get("tray_sub_brands"))
                or _history_text(spool.get("subtype"))
            )

            profile_name = (
                _history_text(spool.get("slicer_filament_name"))
                or subtype
                or (
                    " ".join(
                        part
                        for part in (
                            _history_text(spool.get("brand")),
                            _history_text(tray.get("tray_type")),
                        )
                        if part
                    )
                )
            )

            color = (
                tray.get("tray_color")
                or spool.get("rgba")
            )

            slots.append(
                {
                    "mapping_value": mapping_value,
                    "physical_slot": (
                        None
                        if ams_id >= 128
                        else mapping_value + 1
                    ),
                    "ams_id": ams_id,
                    "tray_id": tray_id,
                    "material": (
                        _history_text(tray.get("tray_type"))
                        or _history_text(spool.get("material"))
                    ),
                    "subtype": subtype,
                    "profile_id": profile_id,
                    "profile_name": profile_name,
                    "tray_info_idx": _history_profile_id(
                        tray.get("tray_info_idx")
                    ),
                    "brand": _history_text(spool.get("brand")),
                    "color": _history_color6(color),
                    "color_name": _history_text(
                        spool.get("color_name")
                    ),
                    "remaining_g": _history_float(remaining),
                    "spool_id": spool.get("id"),
                }
            )

    return slots


def _history_exact_ams_mapping(
    requirements: list[dict[str, Any]],
    live_slots: list[dict[str, Any]],
) -> dict[str, Any]:
    used_mapping_values: set[int] = set()
    matches: list[dict[str, Any]] = []

    for requirement in requirements:
        required_material = _history_upper(
            requirement.get("type")
            or requirement.get("material")
        )
        required_profile = _history_profile_id(
            requirement.get("tray_info_idx")
            or requirement.get("slicer_filament")
        )
        required_color = _history_color6(
            requirement.get("color")
            or requirement.get("rgba")
        )
        needed_g = max(
            0.0,
            _history_float(
                requirement.get("used_grams")
                or requirement.get("used_g")
            )
            or 0.0,
        )
        comfort_g = (
            needed_g + max(5.0, needed_g * 0.10)
            if needed_g > 0
            else 0.0
        )

        ranked: list[tuple[float, dict[str, Any]]] = []

        for slot in live_slots:
            try:
                mapping_value = int(slot.get("mapping_value"))
            except (TypeError, ValueError):
                continue

            if mapping_value in used_mapping_values:
                continue

            slot_material = _history_upper(slot.get("material"))
            slot_profile = _history_profile_id(
                slot.get("profile_id")
                or slot.get("tray_info_idx")
            )
            slot_color = _history_color6(slot.get("color"))
            remaining_g = _history_float(slot.get("remaining_g"))

            material_exact = bool(
                required_material
                and slot_material == required_material
            )

            # Critical V2.1 safety rule:
            # if the 3MF knows its exact filament family/profile,
            # only the same exact ID is eligible.
            profile_exact = bool(
                required_profile
                and slot_profile
                and slot_profile == required_profile
            )

            color_exact = bool(
                required_color
                and slot_color
                and slot_color == required_color
            )

            quantity_ok = (
                True
                if needed_g <= 0
                else (
                    remaining_g is not None
                    and remaining_g >= needed_g
                )
            )

            comfort_ok = (
                True
                if needed_g <= 0
                else (
                    remaining_g is not None
                    and remaining_g >= comfort_g
                )
            )

            # Do NOT even rank a different family:
            # PLA Matte must never become a candidate for a known PLA Basic
            # requirement merely because both are "PLA".
            if not material_exact:
                continue
            if required_profile and not profile_exact:
                continue
            if not required_profile:
                continue

            score = 0.0
            if color_exact:
                score += 100000.0
            if quantity_ok:
                score += 10000.0
            if comfort_ok:
                score += 1000.0
            if remaining_g is not None:
                score += min(remaining_g, 5000.0) / 100.0

            ranked.append(
                (
                    score,
                    {
                        **slot,
                        "material_exact": material_exact,
                        "profile_exact": profile_exact,
                        "color_exact": color_exact,
                        "quantity_ok": quantity_ok,
                        "comfort_ok": comfort_ok,
                    },
                )
            )

        ranked.sort(
            key=lambda item: item[0],
            reverse=True,
        )

        chosen = ranked[0][1] if ranked else None

        if chosen is not None:
            used_mapping_values.add(
                int(chosen["mapping_value"])
            )

        matches.append(
            {
                "requirement": requirement,
                "required_material": required_material,
                "required_profile_id": required_profile,
                "required_color": required_color,
                "needed_g": round(needed_g, 3),
                "comfort_target_g": round(comfort_g, 3),
                "profile_known": bool(required_profile),
                "chosen": chosen,
                "eligible_count": len(ranked),
            }
        )

    profile_known = bool(matches) and all(
        item["profile_known"]
        for item in matches
    )

    all_mapped = bool(matches) and all(
        item["chosen"] is not None
        for item in matches
    )

    profile_exact = bool(
        profile_known
        and all_mapped
        and all(
            item["chosen"].get("profile_exact") is True
            for item in matches
        )
    )

    quantity_ok = bool(
        all_mapped
        and all(
            item["chosen"].get("quantity_ok") is True
            for item in matches
        )
    )

    comfort_ok = bool(
        all_mapped
        and all(
            item["chosen"].get("comfort_ok") is True
            for item in matches
        )
    )

    color_exact = bool(
        all_mapped
        and all(
            (
                not item["required_color"]
                or item["chosen"].get("color_exact") is True
            )
            for item in matches
        )
    )

    proposed_mapping = (
        [
            int(item["chosen"]["mapping_value"])
            for item in matches
        ]
        if profile_exact and quantity_ok
        else []
    )

    return {
        "strict_profile_matching": True,
        "profile_known": profile_known,
        "profile_exact": profile_exact,
        "quantity_ok": quantity_ok,
        "comfort_ok": comfort_ok,
        "color_exact": color_exact,
        "technical_ready": bool(
            profile_exact
            and quantity_ok
        ),
        "proposed_mapping": proposed_mapping,
        "matches": matches,
        "live_slots": live_slots,
    }



# WYLYN3D_HISTORY_MANUAL_FILAMENT_OPTIONS_V2_2
def _history_manual_filament_options(
    requirements: list[dict[str, Any]],
    live_slots: list[dict[str, Any]],
) -> list[dict[str, Any]]:
    groups: list[dict[str, Any]] = []

    for requirement in requirements:
        required_material = _history_upper(
            requirement.get("type")
            or requirement.get("material")
        )
        required_profile = _history_profile_id(
            requirement.get("tray_info_idx")
            or requirement.get("slicer_filament")
        )
        required_color = _history_color6(
            requirement.get("color")
            or requirement.get("rgba")
        )
        needed_g = max(
            0.0,
            _history_float(
                requirement.get("used_grams")
                or requirement.get("used_g")
            )
            or 0.0,
        )
        comfort_g = (
            needed_g + max(5.0, needed_g * 0.10)
            if needed_g > 0
            else 0.0
        )

        options: list[dict[str, Any]] = []

        for slot in live_slots:
            material = _history_upper(slot.get("material"))
            profile = _history_profile_id(
                slot.get("profile_id")
                or slot.get("tray_info_idx")
            )
            color = _history_color6(slot.get("color"))
            remaining_g = _history_float(slot.get("remaining_g"))

            same_material = bool(
                required_material
                and material == required_material
            )
            exact_profile = bool(
                required_profile
                and profile
                and profile == required_profile
            )
            color_exact = bool(
                required_color
                and color
                and color == required_color
            )
            quantity_ok = (
                True
                if needed_g <= 0
                else (
                    remaining_g is not None
                    and remaining_g >= needed_g
                )
            )
            comfort_ok = (
                True
                if needed_g <= 0
                else (
                    remaining_g is not None
                    and remaining_g >= comfort_g
                )
            )

            # The user may intentionally select another filament.
            # The distinction here is not "allowed / forbidden":
            # it determines whether the existing G-code can be reused
            # or whether a fresh slice is required.
            if exact_profile:
                mode = "direct"
                mode_label = "Profil correspondant"
                reslice_required = False
            elif same_material:
                mode = "reslice_profile"
                mode_label = "Autre variante — re-tranchage requis"
                reslice_required = True
            else:
                mode = "reslice_material"
                mode_label = "Autre matière — re-tranchage requis"
                reslice_required = True

            if not quantity_ok:
                availability = "insufficient"
                availability_label = "Quantité insuffisante"
            elif not comfort_ok:
                availability = "low_margin"
                availability_label = "Quantité suffisante, marge faible"
            else:
                availability = "ok"
                availability_label = "Quantité OK"

            # Suggested choice: exact profile first, then exact colour,
            # then comfortable quantity, then remaining weight.
            score = 0.0
            if exact_profile:
                score += 1_000_000.0
            elif same_material:
                score += 100_000.0
            else:
                score += 10_000.0

            if color_exact:
                score += 5_000.0
            if quantity_ok:
                score += 1_000.0
            if comfort_ok:
                score += 200.0
            if remaining_g is not None:
                score += min(remaining_g, 5000.0) / 100.0

            options.append(
                {
                    **slot,
                    "same_material": same_material,
                    "exact_profile": exact_profile,
                    "color_exact": color_exact,
                    "quantity_ok": quantity_ok,
                    "comfort_ok": comfort_ok,
                    "mode": mode,
                    "mode_label": mode_label,
                    "reslice_required": reslice_required,
                    "availability": availability,
                    "availability_label": availability_label,
                    "score": round(score, 3),
                }
            )

        options.sort(
            key=lambda item: float(item.get("score") or 0.0),
            reverse=True,
        )

        suggested = next(
            (
                item
                for item in options
                if item.get("exact_profile")
                and item.get("quantity_ok")
            ),
            None,
        )

        if suggested is None:
            suggested = next(
                (
                    item
                    for item in options
                    if item.get("quantity_ok")
                ),
                options[0] if options else None,
            )

        groups.append(
            {
                "slot_id": requirement.get("slot_id"),
                "requirement": requirement,
                "required_material": required_material,
                "required_profile_id": required_profile,
                "required_color": required_color,
                "needed_g": round(needed_g, 3),
                "comfort_target_g": round(comfort_g, 3),
                "suggested_mapping_value": (
                    suggested.get("mapping_value")
                    if suggested
                    else None
                ),
                "suggested_physical_slot": (
                    suggested.get("physical_slot")
                    if suggested
                    else None
                ),
                "suggested_mode": (
                    suggested.get("mode")
                    if suggested
                    else None
                ),
                "options": options,
            }
        )

    return groups



# WYLYN3D_HISTORY_END_SPOOL_POOL_HELPERS_V2_3
def _history_support_like_filament(slot: dict[str, Any]) -> bool:
    text = " ".join(
        _history_upper(slot.get(key))
        for key in (
            "profile_name",
            "subtype",
            "material",
        )
    )

    return any(
        token in text
        for token in (
            "SUPPORT",
            "PVA",
            "BVOH",
            "SOLUBLE",
        )
    )


def _history_specialty_filament(slot: dict[str, Any]) -> bool:
    text = " ".join(
        _history_upper(slot.get(key))
        for key in (
            "profile_name",
            "subtype",
            "material",
        )
    )

    return any(
        token in text
        for token in (
            "CF",
            "GF",
            "CARBON",
            "GLASS",
            "GLOW",
            "PHOS",
            "WOOD",
            "METAL",
        )
    )


def _history_end_spool_pool(
    requirements: list[dict[str, Any]],
    live_slots: list[dict[str, Any]],
) -> list[dict[str, Any]]:
    groups: list[dict[str, Any]] = []

    for requirement in requirements:
        required_material = _history_upper(
            requirement.get("type")
            or requirement.get("material")
        )
        required_profile = _history_profile_id(
            requirement.get("tray_info_idx")
            or requirement.get("slicer_filament")
        )

        needed_g = max(
            0.0,
            _history_float(
                requirement.get("used_grams")
                or requirement.get("used_g")
            )
            or 0.0,
        )

        comfort_g = (
            needed_g + max(5.0, needed_g * 0.10)
            if needed_g > 0
            else 0.0
        )

        candidates: list[dict[str, Any]] = []
        excluded: list[dict[str, Any]] = []

        for slot in live_slots:
            material = _history_upper(slot.get("material"))
            profile = _history_profile_id(
                slot.get("profile_id")
                or slot.get("tray_info_idx")
            )
            remaining = _history_float(slot.get("remaining_g"))

            same_material = bool(
                required_material
                and material == required_material
            )
            support_like = _history_support_like_filament(slot)
            specialty = _history_specialty_filament(slot)
            exact_profile = bool(
                required_profile
                and profile
                and profile == required_profile
            )

            item = {
                **slot,
                "same_material": same_material,
                "exact_profile": exact_profile,
                "support_like": support_like,
                "specialty_review": specialty,
                "remaining_g": remaining,
            }

            if not same_material:
                item["pool_reason"] = (
                    f"Matière {material or '?'} différente de "
                    f"{required_material or '?'}"
                )
                item["support_interface_candidate"] = True
                excluded.append(item)
                continue

            if support_like:
                item["pool_reason"] = (
                    "Profil de support/soluble exclu du corps de pièce"
                )
                item["support_interface_candidate"] = True
                excluded.append(item)
                continue

            item["pool_reason"] = (
                "Profil correspondant"
                if exact_profile
                else "Même famille matériau — re-tranchage requis"
            )
            item["reslice_required"] = not exact_profile
            item["body_pool_eligible"] = True
            item["remaining_g"] = max(0.0, remaining or 0.0)

            candidates.append(item)

        # Consume the emptiest usable spools first.
        candidates.sort(
            key=lambda item: (
                item.get("remaining_g") is None,
                float(item.get("remaining_g") or 0.0),
                int(item.get("physical_slot") or 9999),
            )
        )

        # Conservative auto-pool:
        # specialty materials are visible but are not auto-selected
        # until hardware/profile compatibility is validated.
        auto_selected: list[dict[str, Any]] = []
        accumulated = 0.0

        for candidate in candidates:
            if candidate.get("specialty_review"):
                continue

            remaining = float(
                candidate.get("remaining_g")
                or 0.0
            )

            if remaining <= 0:
                continue

            auto_selected.append(candidate)
            accumulated += remaining

            if accumulated >= needed_g:
                break

        technical_sufficient = (
            needed_g <= 0
            or accumulated >= needed_g
        )
        comfort_sufficient = (
            needed_g <= 0
            or accumulated >= comfort_g
        )

        groups.append(
            {
                "slot_id": requirement.get("slot_id"),
                "required_material": required_material,
                "required_profile_id": required_profile,
                "needed_g_model": round(needed_g, 3),
                "comfort_target_g_pre_slice": round(comfort_g, 3),
                "candidates": candidates,
                "excluded": excluded,
                "auto_selected_mapping_values": [
                    item.get("mapping_value")
                    for item in auto_selected
                ],
                "auto_selected_physical_slots": [
                    item.get("physical_slot")
                    for item in auto_selected
                ],
                "auto_selected_total_g": round(
                    accumulated,
                    3,
                ),
                "technical_sufficient_pre_slice": technical_sufficient,
                "comfort_sufficient_pre_slice": comfort_sufficient,
                "final_slice_validation_required": True,
                "final_slice_validation_reason": (
                    "Le re-tranchage doit ajouter les purges/transitions "
                    "avant de confirmer la quantité finale."
                ),
            }
        )

    return groups



# WYLYN3D_HISTORY_NATIVE_AMS_BACKUP_HELPERS_V2_4
def _history_native_backup_groups(
    requirements: list[dict[str, Any]],
    live_slots: list[dict[str, Any]],
    status_payload: Any,
) -> dict[str, Any]:
    status = _history_unwrap(status_payload)

    if not isinstance(status, dict):
        status = {}

    raw_backup = status.get("ams_filament_backup")
    backup_state: bool | None

    if raw_backup is True:
        backup_state = True
    elif raw_backup is False:
        backup_state = False
    else:
        backup_state = None

    groups: list[dict[str, Any]] = []

    for requirement in requirements:
        required_profile = _history_profile_id(
            requirement.get("tray_info_idx")
            or requirement.get("slicer_filament")
        )
        required_material = _history_upper(
            requirement.get("type")
            or requirement.get("material")
        )
        required_color = _history_color6(
            requirement.get("color")
            or requirement.get("rgba")
        )

        needed_g = max(
            0.0,
            _history_float(
                requirement.get("used_grams")
                or requirement.get("used_g")
            )
            or 0.0,
        )

        comfort_g = (
            needed_g + max(5.0, needed_g * 0.10)
            if needed_g > 0
            else 0.0
        )

        peers: list[dict[str, Any]] = []

        for slot in live_slots:
            slot_profile = _history_profile_id(
                slot.get("profile_id")
                or slot.get("tray_info_idx")
            )
            slot_material = _history_upper(
                slot.get("material")
            )
            slot_color = _history_color6(
                slot.get("color")
            )

            # Firmware/Bambuddy native backup identity:
            # exact Bambu filament preset/profile + exact colour.
            if not required_profile or slot_profile != required_profile:
                continue

            if required_color and slot_color != required_color:
                continue

            # Extra guard: material should still agree with the 3MF.
            if (
                required_material
                and slot_material
                and slot_material != required_material
            ):
                continue

            remaining = _history_float(
                slot.get("remaining_g")
            )

            peers.append(
                {
                    **slot,
                    "native_backup_peer": True,
                    "remaining_g": remaining,
                }
            )

        # Lowest known inventory first. Unknown quantities are kept visible,
        # but sort after tracked spools.
        peers.sort(
            key=lambda item: (
                item.get("remaining_g") is None,
                float(item.get("remaining_g") or 0.0)
                if item.get("remaining_g") is not None
                else float("inf"),
                int(item.get("physical_slot") or 9999),
            )
        )

        known_total = sum(
            max(0.0, float(item["remaining_g"]))
            for item in peers
            if item.get("remaining_g") is not None
        )
        unknown_count = sum(
            1
            for item in peers
            if item.get("remaining_g") is None
        )

        starting = next(
            (
                item
                for item in peers
                if (
                    item.get("remaining_g") is not None
                    and float(item.get("remaining_g") or 0.0) > 0
                )
            ),
            peers[0] if peers else None,
        )

        peer_count = len(peers)
        has_backup_chain = peer_count >= 2

        quantity_known_sufficient = (
            needed_g <= 0
            or known_total >= needed_g
        )

        comfort_known_sufficient = (
            needed_g <= 0
            or known_total >= comfort_g
        )

        if backup_state is True:
            state_label = "ON"
        elif backup_state is False:
            state_label = "OFF"
        else:
            state_label = "INCONNU"

        groups.append(
            {
                "slot_id": requirement.get("slot_id"),
                "required_profile_id": required_profile,
                "required_material": required_material,
                "required_color": required_color,
                "needed_g": round(needed_g, 3),
                "comfort_target_g": round(comfort_g, 3),
                "backup_state": backup_state,
                "backup_state_label": state_label,
                "peer_count": peer_count,
                "has_backup_chain": has_backup_chain,
                "peers": peers,
                "known_total_g": round(known_total, 3),
                "unknown_quantity_count": unknown_count,
                "known_total_sufficient": quantity_known_sufficient,
                "known_total_comfort": comfort_known_sufficient,
                "starting_mapping_value": (
                    starting.get("mapping_value")
                    if starting
                    else None
                ),
                "starting_physical_slot": (
                    starting.get("physical_slot")
                    if starting
                    else None
                ),
                "starting_remaining_g": (
                    starting.get("remaining_g")
                    if starting
                    else None
                ),
                "wylyn_controls_starting_slot": True,
                "wylyn_controls_followup_order": False,
                "followup_order_note": (
                    "Wylyn3D peut choisir la bobine de départ. "
                    "Après épuisement, les relais entre pairs natifs sont "
                    "gérés par le firmware AMS ; leur ordre n'est pas "
                    "garanti par Wylyn3D."
                ),
                "native_ready_now": bool(
                    backup_state is True
                    and has_backup_chain
                    and quantity_known_sufficient
                ),
                "native_ready_if_backup_enabled": bool(
                    backup_state is False
                    and has_backup_chain
                    and quantity_known_sufficient
                ),
            }
        )

    return {
        "ams_filament_backup": backup_state,
        "groups": groups,
        "read_only": True,
        "toggle_available_in_bambuddy": True,
        "toggle_route_documented": "/api/v1/printers/{printer_id}/ams-backup",
        "toggle_used_by_wylyn": False,
    }


@router.get("/api/prints/history/{archive_id}/preflight")
async def history_preflight(archive_id: int) -> dict[str, Any]:
    archive = await _history_get_json(f"/api/v1/archives/{archive_id}")
    if not isinstance(archive, dict):
        raise HTTPException(502, "Archive Bambuddy invalide.")

    _, _, configured_printer_id = _history_config()
    printer_id = int(archive.get("printer_id") or configured_printer_id or 0)

    try:
        plates_raw = await _history_get_json(f"/api/v1/archives/{archive_id}/plates")
    except HTTPException:
        plates_raw = []

    plates = _history_normalize_plates(plates_raw)

    plate_id = _history_resolve_plate_id(archive, plates)

    params: dict[str, Any] = {}
    if plate_id is not None:
        params["plate_id"] = plate_id

    requirements = await _history_get_json(
        f"/api/v1/archives/{archive_id}/filament-requirements",
        params=params,
    )

    printer: dict[str, Any] | None = None
    printer_error: str | None = None
    if printer_id > 0:
        try:
            printer_raw = await _history_get_json(f"/api/v1/printers/{printer_id}")
            if isinstance(printer_raw, dict):
                printer = printer_raw
        except HTTPException as exc:
            printer_error = str(exc.detail)

    archive_model = archive.get("sliced_for_model")
    printer_model = printer.get("model") if printer else None
    model_compatible = bool(
        _history_model_key(archive_model)
        and _history_model_key(printer_model)
        and _history_model_key(archive_model) == _history_model_key(printer_model)
    )
    awaiting_plate_clear = bool(printer.get("awaiting_plate_clear") if printer else False)
    filaments = []
    if isinstance(requirements, dict) and isinstance(requirements.get("filaments"), list):
        filaments = [
            item
            for item in requirements["filaments"]
            if isinstance(item, dict)
        ]

    ams_exact: dict[str, Any] = {
        "strict_profile_matching": True,
        "profile_known": False,
        "profile_exact": False,
        "quantity_ok": False,
        "comfort_ok": False,
        "color_exact": False,
        "technical_ready": False,
        "proposed_mapping": [],
        "matches": [],
        "live_slots": [],
        "manual_choices": [],
        "end_spool_pools": [],
        "native_backup": {
            "ams_filament_backup": None,
            "groups": [],
            "read_only": True,
            "toggle_used_by_wylyn": False,
        },
        "error": None,
    }

    if printer_id > 0:
        try:
            status_raw = await _history_get_json(
                f"/api/v1/printers/{printer_id}/status"
            )
            remain_raw = await _history_get_json(
                f"/api/v1/printers/{printer_id}/inventory-remain"
            )
            spools_raw = await _history_get_json(
                "/api/v1/inventory/spools"
            )

            live_slots = _history_live_ams_slots(
                status_raw,
                remain_raw,
                spools_raw,
            )

            ams_exact = _history_exact_ams_mapping(
                filaments,
                live_slots,
            )
            ams_exact["manual_choices"] = (
                _history_manual_filament_options(
                    filaments,
                    live_slots,
                )
            )
            ams_exact["end_spool_pools"] = (
                _history_end_spool_pool(
                    filaments,
                    live_slots,
                )
            )
            ams_exact["native_backup"] = (
                _history_native_backup_groups(
                    filaments,
                    live_slots,
                    status_raw,
                )
            )
            ams_exact["error"] = None
        except HTTPException as exc:
            ams_exact["error"] = str(exc.detail)

    checks = {
        "archive_readable": True,
        "printer_reachable": printer is not None,
        "model_compatible": model_compatible,
        "plate_clear": not awaiting_plate_clear,
        "ams_mapping_verified": bool(
            ams_exact.get("technical_ready")
        ),
        "filament_profile_known": bool(
            ams_exact.get("profile_known")
        ),
        "filament_profile_exact": bool(
            ams_exact.get("profile_exact")
        ),
        "quantity_live": bool(
            ams_exact.get("quantity_ok")
        ),
    }

    return {
        "status": "ok",
        "read_only": True,
        "archive_id": archive_id,
        "printer_id": printer_id,
        "printer_name": printer.get("name") if printer else None,
        "printer_state": (printer.get("state") or printer.get("status")) if printer else None,
        "printer_error": printer_error,
        "archive_model": archive_model,
        "printer_model": printer_model,
        "plate_id": plate_id,
        "resolved_plate_id": plate_id,
        "plates": plates,
        "bed_type": archive.get("bed_type"),
        "awaiting_plate_clear": awaiting_plate_clear,
        "filaments": filaments,
        "ams_exact": ams_exact,
        "checks": checks,
        "safe_to_prepare": all(
            (
                checks["archive_readable"],
                checks["printer_reachable"],
                checks["model_compatible"],
                checks["plate_clear"],
            )
        ),
        "safe_to_relaunch": bool(
            all(
                (
                    checks["archive_readable"],
                    checks["printer_reachable"],
                    checks["model_compatible"],
                    checks["plate_clear"],
                )
            )
            and ams_exact.get("technical_ready")
        ),
        "queue_enabled": False,
        "queue_reason": "READONLY_V2_4_NATIVE_BACKUP_PLANNED_BUT_QUEUE_LOCKED",
    }

