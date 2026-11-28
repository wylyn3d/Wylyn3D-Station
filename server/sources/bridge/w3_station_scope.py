"""Wylyn3D Phase 5C: explicit, least-privilege station bearer scope.

Never grant Web/print/admin privileges solely because a request carries the
station's bearer token. Phase 5C is installed non-enforcing until explicitly
activated. Entries come from firmware V1.8.90 (including infrequent NFC paths).
"""
from __future__ import annotations

import json
import re
from pathlib import Path
from functools import lru_cache

# Method + FastAPI route template. No /api/mobile, /api/prints,
# /api/makerworld, /api/bambuddy, /api/auth/web, or simulation APIs.
STATION_RULES: tuple[tuple[str, str], ...] = (
    ("GET", "/api/health"),
    ("GET", "/api/nfc/dual/status"),
    ("POST", "/api/nfc/dual/event"),
    ("GET", "/api/nfc/dual/write-job/{side}/{uid}"),
    ("POST", "/api/nfc/dual/write-result"),
    ("DELETE", "/api/nfc/dual/session/{spool_id}"),
    ("GET", "/api/offline-weight/sync-status"),
    ("POST", "/api/station/scale/live"),
    ("GET", "/api/station/spools"),
    ("GET", "/api/station/product-options"),
    ("GET", "/api/station/product-favorites"),
    ("POST", "/api/station/product-favorites/toggle"),
    ("GET", "/api/station/product-facet-favorites"),
    ("POST", "/api/station/product-facet-favorites/toggle"),
    ("GET", "/api/station/nfc/capabilities"),
    ("POST", "/api/station/nfc/pair-check"),
    ("POST", "/api/station/nfc/recycle-plan"),
    ("POST", "/api/station/nfc/recycle-confirm"),
    ("GET", "/api/station/nfc/weight-dirty"),
    ("POST", "/api/station/nfc/weight-job"),
    ("POST", "/api/station/nfc/weight-result"),
    ("POST", "/api/station/nfc/weight-jobs-batch"),
    ("POST", "/api/station/nfc/weight-results-batch"),
    ("POST", "/api/station/nfc/weight"),
    ("POST", "/api/station/nfc/weight-commit-plan"),
    ("POST", "/api/station/nfc/finalize"),
    ("GET", "/api/station/nfc/session-status/{spool_id}"),
    ("POST", "/api/station/nfc/session/start"),
    ("POST", "/api/station/nfc/probe"),
    ("GET", "/api/station/nfc/probe/bambu-keys/{uid}"),
    ("POST", "/api/station/nfc/external-create"),
    ("POST", "/api/spool/identify"),
    ("POST", "/api/spool/process-weigh"),
    ("GET", "/api/spool/destinations/options"),
    ("POST", "/api/spool/destinations/apply"),
    ("POST", "/api/spool/queue-nfc-write"),
    ("POST", "/api/spool/cancel-nfc-write"),
    ("POST", "/api/spool/recycle-create"),
    ("POST", "/api/tags/release-check"),
    ("POST", "/api/tags/release"),
)


def _regex_from_template(template: str) -> re.Pattern[str]:
    fragments = []
    for part in re.split(r"(\{[a-zA-Z_][a-zA-Z0-9_]*\})", template):
        if part.startswith('{') and part.endswith('}'):
            fragments.append(r'[^/]{1,256}')
        else:
            fragments.append(re.escape(part))
    return re.compile(r'\A' + ''.join(fragments) + r'\Z')


_COMPILED = tuple((method, _regex_from_template(path)) for method, path in STATION_RULES)


def station_route_allowed(method: str, path: str) -> bool:
    # FastAPI may normalize path placeholders in audit metrics. The same
    # segment matching intentionally works for both concrete and template paths.
    return any(method == accepted and regexp.fullmatch(path)
               for accepted, regexp in _COMPILED)


# Preserve the last known mode if there is a transient bind-mount read issue.
# If the config is unreadable at first check, deny station bearer elevation
# rather than silently grant broad station privileges.
_last_scope_enforced = True


def scope_enforced(config_path: Path) -> bool:
    global _last_scope_enforced
    try:
        cfg = json.loads(Path(config_path).read_text(encoding='utf-8'))
        if isinstance(cfg, dict):
            _last_scope_enforced = cfg.get('station_token_scope_enforcement') is True
    except (OSError, ValueError):
        pass
    return _last_scope_enforced


# Only an aggregate count is kept. A denied request never records a raw path,
# which could otherwise contain NFC UIDs or other user supplied identifiers.
_denied_station_token_calls = 0


def record_station_scope_denial() -> None:
    global _denied_station_token_calls
    _denied_station_token_calls += 1


def audit_station_routes(observed_counts: dict) -> dict:
    """Sanitized existing Phase4 route templates only; never raw URLs or NFC UIDs."""
    rows = []
    for (method, route), stats in observed_counts.items():
        if not isinstance(route, str) or not route.startswith('/api/'):
            continue
        if '/<unmatched>' in route:  # do not display unrecognized user URLs
            continue
        calls = int(stats.get('station', 0))
        if not calls:
            continue
        rows.append({'method': method, 'route': route,
                     'station_calls': calls,
                     'allowed_by_5c': station_route_allowed(method, route)})
    rows.sort(key=lambda r:(not r['allowed_by_5c'], -r['station_calls'], r['route']))
    return {'routes': rows,
            'station_token_denied_since_restart': _denied_station_token_calls,
            'uncovered_count': sum(1 for r in rows if not r['allowed_by_5c']),
            'observed_station_routes': len(rows),
            'note': 'Observation depuis le dernier redemarrage du Bridge ; usages NFC rares non necessairement observes.'}
