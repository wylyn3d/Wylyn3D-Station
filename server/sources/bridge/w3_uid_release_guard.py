"""P28J R2 candidate: durable cross-process UID release and NFC write fences.

SQLite transactions protect a single Bridge DB. They are NOT distributed
transactions with Bambuddy. A failed/ambiguous release remains needs_review.
No automatic lease expiry and no automatic owner reassignment.
"""
from __future__ import annotations

import secrets
import time
from functools import wraps

from fastapi import HTTPException


SCHEMA = """
CREATE TABLE IF NOT EXISTS w3_uid_release_guard (
    uid TEXT PRIMARY KEY,
    token TEXT NOT NULL,
    state TEXT NOT NULL CHECK (state IN ('reserved', 'remote_started', 'needs_review')),
    created_at REAL NOT NULL,
    updated_at REAL NOT NULL
);
CREATE TABLE IF NOT EXISTS w3_uid_nfc_write_lease (
    uid TEXT PRIMARY KEY,
    kind TEXT NOT NULL CHECK(kind IN ('single_write', 'weight_update')),
    spool_id INTEGER NOT NULL CHECK(spool_id > 0),
    revision INTEGER NOT NULL CHECK(revision >= 0),
    created_at REAL NOT NULL
);
"""


def ensure_tables(connection):
    # Only call in controlled initialization. Do not executescript during an
    # existing BEGIN IMMEDIATE: sqlite executescript may implicitly COMMIT.
    connection.executescript(SCHEMA)


def _held(connection, uid):
    return connection.execute(
        'SELECT state FROM w3_uid_release_guard WHERE uid=?', (uid,)
    ).fetchone()


def assert_not_releasing(connection, uid):
    row = _held(connection, uid)
    if row:
        raise HTTPException(409, detail={
            'message': 'UID en cours de liberation ou attente verification manuelle.',
            'uid': uid, 'state': row['state'],
        })


def _active_write_lease(connection, uid):
    return connection.execute(
        'SELECT kind, spool_id, revision FROM w3_uid_nfc_write_lease WHERE uid=?',
        (uid,),
    ).fetchone()


def _is_unfinished_weight(connection, uid):
    # The latest ready revision is authoritative; an older dirty revision
    # superseded by a fully verified newer one must not block forever.
    row = connection.execute('''
        SELECT 1 FROM w3_nfc_1831_weights AS w
        WHERE (w.left_uid=? OR w.right_uid=?) AND w.status IN ('ready','pending_bambuddy')
          AND (w.status='pending_bambuddy' OR w.left_verified=0 OR w.right_verified=0)
          AND w.revision = (
            SELECT MAX(v.revision) FROM w3_nfc_1831_weights AS v
            WHERE v.spool_id=w.spool_id
          )
        LIMIT 1
    ''', (uid, uid)).fetchone()
    return bool(row)


def reserve_release(connection, uid):
    """Must be called *inside* caller's BEGIN IMMEDIATE transaction."""
    assert_not_releasing(connection, uid)
    # All checks done while holding SQLite's write reservation so other
    # writers issuing jobs can't slip in between the checks and INSERT.
    active = connection.execute('''
        SELECT 1 FROM w3_nfc_1831_tx
        WHERE uid=? AND state='prepared' LIMIT 1
    ''', (uid,)).fetchone()
    if active or _active_write_lease(connection, uid) or _is_unfinished_weight(connection, uid):
        raise HTTPException(409, detail={
            'message': 'Ecriture NFC en cours ou poids non acquitte ; liberation refusee.',
            'uid': uid,
        })
    token = secrets.token_hex(24)
    now = time.time()
    connection.execute('''
        INSERT INTO w3_uid_release_guard(uid, token, state, created_at, updated_at)
        VALUES (?,?,?,?,?)
    ''', (uid, token, 'reserved', now, now))
    return token


def mark_remote_started(connect_db, uid):
    """Durably mark the PATCH as potentially executed BEFORE sending it.

    A missing guard rejects instead of attempting an unprotected remote write.
    Only the release endpoint must call this helper, never the Station.
    """
    with connect_db() as c:
        c.execute('BEGIN IMMEDIATE')
        row = c.execute(
            'SELECT token, state FROM w3_uid_release_guard WHERE uid=?', (uid,)
        ).fetchone()
        if not row or row['state'] != 'reserved':
            raise HTTPException(409, 'Reservation de liberation absente avant PATCH.')
        transition(c, uid, row['token'], 'remote_started')
        c.commit()


def transition(connection, uid, token, state):
    if state not in ('remote_started', 'needs_review'):
        raise ValueError('Invalid release transition')
    row = connection.execute('''
        UPDATE w3_uid_release_guard SET state=?,updated_at=?
        WHERE uid=? AND token=?
    ''', (state, time.time(), uid, token))
    if row.rowcount != 1:
        raise HTTPException(409, 'Reservation de liberation perdue. Intervention requise.')


def finish(connection, uid, token):
    row = connection.execute('''
        DELETE FROM w3_uid_release_guard WHERE uid=? AND token=?
    ''', (uid, token))
    if row.rowcount != 1:
        raise HTTPException(409, 'Reservation de liberation absente en fin de transaction.')


def claim_write_lease(connection, uid, kind, spool_id, revision):
    """Must be called under BEGIN IMMEDIATE; never silently replaces a lease."""
    assert_not_releasing(connection, uid)
    previous = _active_write_lease(connection, uid)
    if previous:
        if (previous['kind'] == kind and int(previous['spool_id']) == int(spool_id)
                and int(previous['revision']) == int(revision)):
            return  # repeat issuance of the exact same job is idempotent
        raise HTTPException(409, 'Autre ecriture NFC en cours sur cet UID.')
    connection.execute('''
        INSERT INTO w3_uid_nfc_write_lease(uid, kind, spool_id, revision, created_at)
        VALUES (?,?,?,?,?)
    ''', (uid, kind, int(spool_id), int(revision), time.time()))


def finish_write_lease(connection, uid, kind, spool_id, revision):
    connection.execute('''
        DELETE FROM w3_uid_nfc_write_lease
        WHERE uid=? AND kind=? AND spool_id=? AND revision=?
    ''', (uid, kind, int(spool_id), int(revision)))


def protect_release(connect_db, normalize_uid):
    """Decorator on the *registered* FastAPI endpoint, not a detached handler.

    The original endpoint does the business check, PATCH, verify and local
    SQLite cleanup. The release reservation stays in the DB across every
    await, and only disappears after local commit and successful response.
    If anything goes wrong, leave a needs_review guard after restart.
    """
    def apply(fn):
        @wraps(fn)
        async def wrapped(payload):
            uid = normalize_uid(payload.uid)
            with connect_db() as c:
                c.execute('BEGIN IMMEDIATE')
                token = reserve_release(c, uid)
                c.commit()
            try:
                result = await fn(payload)
            except BaseException:
                with connect_db() as c:
                    c.execute('BEGIN IMMEDIATE')
                    state = c.execute('''SELECT state FROM w3_uid_release_guard
                                         WHERE uid=? AND token=?''', (uid, token)).fetchone()
                    if state is None:
                        raise HTTPException(409, 'Reservation NFC perdue pendant erreur.')
                    if state['state'] == 'reserved':
                        # The original release function has never attempted
                        # a remote PATCH, so its remote state is unchanged.
                        finish(c, uid, token)
                    else:
                        transition(c, uid, token, 'needs_review')
                    c.commit()
                raise
            # The base handler already finished the local commit. If the
            # process dies here, the durable reservation remains on disk.
            with connect_db() as c:
                c.execute('BEGIN IMMEDIATE')
                finish(c, uid, token)
                c.commit()
            return result
        return wrapped
    return apply
