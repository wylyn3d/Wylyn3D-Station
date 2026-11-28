"""P28J R14 experimental, fail-closed persistent create intent guard.

NOT integrated with live FastAPI, Bambuddy, Docker, or firmware.
The caller MUST authenticate the principal, canonicalize the ACTUAL outgoing
Bambuddy payload, reserve before any remote action, transition to remote_started
before sending, and never retry a pending/unknown request automatically.
"""
from __future__ import annotations

from contextlib import closing
from dataclasses import dataclass, field
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import secrets
import sqlite3
from typing import Any

_ID = re.compile(r"[0-9a-f]{32}\Z")
_DIGEST = re.compile(r"[0-9a-f]{64}\Z")
_STATES = {"reserved", "remote_started", "needs_review", "confirmed"}


class IntentError(RuntimeError):
    pass


class IntentConflict(IntentError):
    """Idempotency key was already bound to other principal or payload."""


class IntentTransitionError(IntentError):
    """State change was rejected; do not send/resent the remote request."""


@dataclass(frozen=True)
class Intent:
    key: str
    status: str
    spool_id: int | None
    new: bool
    claim_token: str | None = field(default=None, repr=False, compare=False)


def payload_digest(outgoing_payload: dict[str, Any]) -> str:
    """Fingerprint the effective outgoing Bambuddy request, not raw form JSON."""
    if not isinstance(outgoing_payload, dict):
        raise ValueError("Outgoing payload must be an object")
    encoded = json.dumps(outgoing_payload, ensure_ascii=False, sort_keys=True,
                         separators=(",", ":"), allow_nan=False).encode("utf-8")
    return hashlib.sha256(encoded).hexdigest()


def _validate_identifiers(key: str, principal_hash: str, outgoing_hash: str) -> None:
    if not isinstance(key, str) or _ID.fullmatch(key) is None:
        raise ValueError("Idempotency key must be a 32-character lowercase hex string")
    if not isinstance(principal_hash, str) or _DIGEST.fullmatch(principal_hash) is None:
        raise ValueError("A verified principal's 64-character digest is required")
    if not isinstance(outgoing_hash, str) or _DIGEST.fullmatch(outgoing_hash) is None:
        raise ValueError("Canonical outgoing payload digest is required")


def _now() -> str:
    return datetime.now(timezone.utc).isoformat()


class IntentLedger:
    """SQLite admission ledger. No network actions. Each call opens its own connection."""

    def __init__(self, db_path: str | Path):
        self.db_path = Path(db_path)

    def _connect(self) -> sqlite3.Connection:
        # No implicit creation of the parent dir; missing/unwritable storage
        # stops all writes before the remote side can be contacted.
        if not self.db_path.parent.is_dir():
            raise IntentError("Guard storage directory absent")
        conn = sqlite3.connect(str(self.db_path), timeout=10, isolation_level=None)
        try:
            conn.row_factory = sqlite3.Row
            conn.execute("PRAGMA busy_timeout = 10000")
            conn.execute("PRAGMA synchronous = FULL")
            return conn
        except BaseException:
            conn.close()
            raise

    def initialize(self) -> None:
        with closing(self._connect()) as db:
            db.execute("BEGIN IMMEDIATE")
            try:
                db.execute("""
                  CREATE TABLE IF NOT EXISTS w3_create_intents (
                    intent_key TEXT PRIMARY KEY,
                    principal_hash TEXT NOT NULL,
                    payload_hash TEXT NOT NULL,
                    claim_digest TEXT NOT NULL,
                    status TEXT NOT NULL CHECK(status IN
                      ('reserved','remote_started','needs_review','confirmed')),
                    spool_id INTEGER CHECK(spool_id IS NULL OR spool_id > 0),
                    created_at TEXT NOT NULL,
                    updated_at TEXT NOT NULL,
                    CHECK((status = 'confirmed') = (spool_id IS NOT NULL))
                  )
                """)
                db.execute("COMMIT")
            except BaseException:
                db.execute("ROLLBACK")
                raise

    def reserve(self, key: str, principal_hash: str, outgoing_hash: str) -> Intent:
        _validate_identifiers(key, principal_hash, outgoing_hash)
        with closing(self._connect()) as db:
            db.execute("BEGIN IMMEDIATE")
            try:
                row = db.execute("SELECT * FROM w3_create_intents WHERE intent_key=?", (key,)).fetchone()
                if row is None:
                    now = _now()
                    claim_token = secrets.token_hex(32)
                    claim_digest = hashlib.sha256(claim_token.encode("ascii")).hexdigest()
                    db.execute("""INSERT INTO w3_create_intents
                      (intent_key,principal_hash,payload_hash,claim_digest,status,spool_id,created_at,updated_at)
                      VALUES(?,?,?,?,'reserved',NULL,?,?)""",
                      (key, principal_hash, outgoing_hash, claim_digest, now, now))
                    outcome = Intent(key=key, status="reserved", spool_id=None,
                                     new=True, claim_token=claim_token)
                else:
                    if row["principal_hash"] != principal_hash or row["payload_hash"] != outgoing_hash:
                        raise IntentConflict("Idempotency key already bound to different request")
                    outcome = Intent(key=key, status=row["status"],
                                     spool_id=row["spool_id"], new=False)
                db.execute("COMMIT")
                return outcome
            except BaseException:
                db.execute("ROLLBACK")
                raise

    def _transition(self, key: str, expected: str, target: str, spool_id: int | None = None) -> Intent:
        if not isinstance(key, str) or _ID.fullmatch(key) is None:
            raise ValueError("Invalid idempotency key")
        if target not in _STATES or expected not in _STATES:
            raise ValueError("Invalid state")
        if target == "confirmed" and (not isinstance(spool_id, int) or isinstance(spool_id, bool) or spool_id <= 0):
            raise ValueError("Positive spool ID required")
        if target != "confirmed" and spool_id is not None:
            raise ValueError("Unexpected spool ID")
        with closing(self._connect()) as db:
            db.execute("BEGIN IMMEDIATE")
            try:
                cursor = db.execute("""UPDATE w3_create_intents SET status=?, spool_id=?, updated_at=?
                    WHERE intent_key=? AND status=?""", (target, spool_id, _now(), key, expected))
                if cursor.rowcount != 1:
                    raise IntentTransitionError("Intent missing or in a different state; remote send forbidden")
                db.execute("COMMIT")
                return Intent(key=key, status=target, spool_id=spool_id, new=False)
            except BaseException:
                db.execute("ROLLBACK")
                raise

    def begin_remote(self, key: str, claim_token: str) -> Intent:
        """Exactly one fresh reservation owner can authorize the remote POST.

        A resumed/stale reservation cannot regain a claim after crash. This may
        require manual review even when the request never left this process.
        """
        if not isinstance(key, str) or _ID.fullmatch(key) is None:
            raise ValueError("Invalid idempotency key")
        if not isinstance(claim_token, str) or _DIGEST.fullmatch(claim_token) is None:
            raise IntentTransitionError("Fresh reservation claim required")
        digest = hashlib.sha256(claim_token.encode("ascii")).hexdigest()
        with closing(self._connect()) as db:
            db.execute("BEGIN IMMEDIATE")
            try:
                cursor = db.execute("""UPDATE w3_create_intents
                    SET status='remote_started', updated_at=?
                    WHERE intent_key=? AND status='reserved' AND claim_digest=?""",
                    (_now(), key, digest))
                if cursor.rowcount != 1:
                    raise IntentTransitionError("Claim no longer valid; remote send forbidden")
                db.execute("COMMIT")
                return Intent(key, "remote_started", None, False)
            except BaseException:
                db.execute("ROLLBACK")
                raise

    def confirm(self, key: str, spool_id: int) -> Intent:
        return self._transition(key, "remote_started", "confirmed", spool_id)

    def mark_uncertain(self, key: str) -> Intent:
        return self._transition(key, "remote_started", "needs_review")

    def get(self, key: str) -> Intent | None:
        if not isinstance(key, str) or _ID.fullmatch(key) is None:
            raise ValueError("Invalid idempotency key")
        with closing(self._connect()) as db:
            row = db.execute("SELECT status,spool_id FROM w3_create_intents WHERE intent_key=?", (key,)).fetchone()
        if row is None:
            return None
        return Intent(key=key, status=row["status"], spool_id=row["spool_id"], new=False)
