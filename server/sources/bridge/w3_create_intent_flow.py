"""P28J-R14 experimental async orchestration of the durable creation ledger.

IMPORTANT: no application endpoint is wired to this module. Designed for the
untagged, unweighed create-only path: NFC and weight side effects are excluded.
Only a separately authenticated service may pass principal_hash. The callback
must perform one Bambuddy POST and no other mutations.
"""
from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Awaitable, Callable
from w3_create_intent_guard import IntentLedger, IntentError, payload_digest


@dataclass(frozen=True)
class GuardedResult:
    decision: str
    spool_id: int | None = None


async def guarded_create_untagged(
    *, ledger: IntentLedger, idempotency_key: str, principal_hash: str,
    outgoing_payload: dict[str, Any],
    send_once: Callable[[dict[str, Any]], Awaitable[Any]],
) -> GuardedResult:
    """Never repeat remote POST for a previously reserved key.

    Even a reservation whose process died BEFORE sending cannot be replayed
    automatically, because we cannot safely recover the private claim token.
    """
    if not isinstance(outgoing_payload, dict):
        raise ValueError("Outgoing payload must be an object")
    # No arbitrary mutable payload reference across awaits; prevent the caller
    # changing what we fingerprint after recording the intent.
    import copy
    safe_payload = copy.deepcopy(outgoing_payload)
    forbidden = ("tag_uid", "tag_type", "last_scale_weight", "last_weighed_at")
    if any(safe_payload.get(k) is not None for k in forbidden):
        raise ValueError("R14 candidate permits only untagged, unweighed creates")
    digest = payload_digest(safe_payload)
    intent = ledger.reserve(idempotency_key, principal_hash, digest)
    if not intent.new:
        if intent.status == "confirmed":
            return GuardedResult("already_confirmed", intent.spool_id)
        return GuardedResult("blocked_" + intent.status)
    if not intent.claim_token:
        raise IntentError("No fresh claim after reservation")
    ledger.begin_remote(idempotency_key, intent.claim_token)
    # The transition above commits BEFORE any remote request is attempted.
    try:
        response = await send_once(safe_payload)
    except Exception:
        # Cancellation/kill can leave 'remote_started', which also blocks replays.
        ledger.mark_uncertain(idempotency_key)
        return GuardedResult("needs_review")
    spool_id = response.get("id") if isinstance(response, dict) else None
    if not isinstance(spool_id, int) or isinstance(spool_id, bool) or spool_id <= 0:
        ledger.mark_uncertain(idempotency_key)
        return GuardedResult("needs_review")
    # If this SQLite write fails after the remote commit, the durable
    # 'remote_started' state remains and we MUST NOT claim success/retry.
    ledger.confirm(idempotency_key, spool_id)
    return GuardedResult("created", spool_id)
