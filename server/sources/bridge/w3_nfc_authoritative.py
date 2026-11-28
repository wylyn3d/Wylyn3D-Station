"""Wylyn3D 1.8.31: consentement NFC durable et copie du poids autoritaire.

Pas de lecture du poids NFC vers Bambuddy. Toutes les mutations commencent
par les UID du Bridge et une lecture Bambuddy. Un resultat NFC n'est accepte
que pour un job explicitement emis. Les transactions inachevees restent en base.
"""
from __future__ import annotations
import asyncio
import hashlib
import json
import math
import secrets
import struct
import time
import zlib
from datetime import datetime, timezone
from fastapi import HTTPException
import w3_uid_release_guard as _w3_uid_guard

VERSION = "1.8.37"
SLOT_PAGES = (112, 120)
MAX_STATIC_BYTES = (112 - 4) * 4


def fail(code, message, **data):
    raise HTTPException(status_code=code, detail=message if not data else {"message": message, **data})


def weight_block(spool, revision, gross, tare, remaining):
    core = struct.pack(">4sIIiii", b"W3W1", spool, revision, gross, tare, remaining)
    return core + struct.pack(">II", zlib.crc32(core), revision)


def decode_weight_block(data):
    if len(data) != 32 or data[:4] != b"W3W1":
        return None
    magic, spool, revision, gross, tare, remaining, crc, commit = struct.unpack(">4sIIiiiII", data)
    if commit != revision or crc != zlib.crc32(data[:24]):
        return None
    return {"spool_id": spool, "revision": revision, "gross_g": gross, "tare_g": tare, "remaining_g": remaining}


# WYLYN3D_NDEF_WEIGHT_PATCH_V3
_WEIGHT_PHONE_LANG = b"\x02fr"


def _weight_phone_field(value, max_bytes=64):
    value = (
        str(value or "")
        .replace("|", "/")
        .replace("\r", " ")
        .replace("\n", " ")
        .strip()
    )

    raw = value.encode("utf-8")[:max_bytes]

    return raw.decode(
        "utf-8",
        errors="ignore",
    ).strip()


def _weight_trim_last_utf8(value):
    if not value:
        return value

    return value[:-1].rstrip()


def _weight_phone_payload(
    metadata,
    remaining,
    max_text_bytes=45,
):
    remaining = max(
        0,
        min(
            99999,
            int(round(float(remaining))),
        ),
    )

    brand = (
        _weight_phone_field(
            metadata.get("brand"),
            64,
        )
        or "?"
    )

    material = (
        _weight_phone_field(
            metadata.get("type"),
            64,
        )
        or "?"
    )

    color = (
        _weight_phone_field(
            metadata.get("color"),
            64,
        )
        or "?"
    )

    def render():
        return (
            f"W3|{brand}"
            f"|{material}"
            f"|{color}"
            f"|{remaining:05d}g"
        )

    # On preserve la matiere le plus longtemps possible.
    while (
        len(render().encode("utf-8"))
        > max_text_bytes
    ):
        if len(color) > 1:
            color = _weight_trim_last_utf8(
                color
            )
            continue

        if len(brand) > 1:
            brand = _weight_trim_last_utf8(
                brand
            )
            continue

        if len(material) > 1:
            material = _weight_trim_last_utf8(
                material
            )
            continue

        raise ValueError(
            "Texte telephone impossible a compacter"
        )

    return (
        b"\x02fr"
        + render().encode("utf-8")
    )


def _weight_make_text_record(
    payload,
    *,
    mb,
    me,
):
    if len(payload) > 255:
        raise ValueError(
            "Record Text trop grand"
        )

    header = (
        (0x80 if mb else 0)
        | (0x40 if me else 0)
        | 0x10
        | 0x01
    )

    return (
        bytes(
            [
                header,
                1,
                len(payload),
            ]
        )
        + b"T"
        + payload
    )


def _weight_ndef_wrap(message):
    size = len(message)

    if size < 0xFF:
        return (
            bytes([0x03, size])
            + message
            + b"\xFE"
        )

    if size > 0xFFFF:
        raise ValueError(
            "NDEF trop grand"
        )

    return (
        b"\x03\xFF"
        + size.to_bytes(2, "big")
        + message
        + b"\xFE"
    )


def _weight_parse_records(message):
    records = []
    cursor = 0

    while cursor < len(message):
        start = cursor

        if cursor + 3 > len(message):
            raise ValueError(
                "Record NDEF tronque"
            )

        flags = message[cursor]
        cursor += 1

        if flags & 0x20:
            raise ValueError(
                "Record chunked non supporte"
            )

        type_len = message[cursor]
        cursor += 1

        if flags & 0x10:
            payload_len = message[cursor]
            cursor += 1
        else:
            if cursor + 4 > len(message):
                raise ValueError(
                    "Longueur NDEF tronquee"
                )

            payload_len = int.from_bytes(
                message[cursor:cursor + 4],
                "big",
            )

            cursor += 4

        id_len = 0

        if flags & 0x08:
            if cursor >= len(message):
                raise ValueError(
                    "ID NDEF tronque"
                )

            id_len = message[cursor]
            cursor += 1

        type_start = cursor
        type_end = (
            type_start + type_len
        )

        if type_end > len(message):
            raise ValueError(
                "Type NDEF tronque"
            )

        type_data = bytes(
            message[
                type_start:type_end
            ]
        )

        cursor = type_end

        if cursor + id_len > len(message):
            raise ValueError(
                "ID NDEF invalide"
            )

        cursor += id_len

        payload_start = cursor
        payload_end = (
            payload_start + payload_len
        )

        if payload_end > len(message):
            raise ValueError(
                "Payload NDEF tronque"
            )

        payload = bytes(
            message[
                payload_start:payload_end
            ]
        )

        records.append({
            "flags": flags,
            "tnf": flags & 0x07,
            "type": type_data,
            "payload": payload,
            "raw": bytes(
                message[
                    start:payload_end
                ]
            ),
        })

        cursor = payload_end

    if cursor != len(message):
        raise ValueError(
            "Message NDEF invalide"
        )

    return records


def _weight_ndef_patch(
    image_hex,
    remaining,
):
    raw = bytes.fromhex(
        image_hex
    )

    if (
        len(raw) != MAX_STATIC_BYTES
        or not raw
        or raw[0] != 0x03
    ):
        raise ValueError(
            "Image NDEF invalide"
        )

    pos = 1
    first_len = raw[pos]
    pos += 1

    if first_len == 0xFF:
        if pos + 2 > len(raw):
            raise ValueError(
                "TLV tronque"
            )

        size = int.from_bytes(
            raw[pos:pos + 2],
            "big",
        )

        pos += 2
    else:
        size = first_len

    message_end = pos + size

    if (
        message_end >= len(raw)
        or
        raw[message_end] != 0xFE
    ):
        raise ValueError(
            "Terminaison NDEF invalide"
        )

    message = bytes(
        raw[pos:message_end]
    )

    records = _weight_parse_records(
        message
    )

    metadata = None

    for record in records:
        if (
            record["tnf"] == 0x02
            and
            record["type"]
            ==
            b"application/vnd.wylyn3d.spool+json"
        ):
            metadata = json.loads(
                record["payload"]
            )

            break

    if not isinstance(
        metadata,
        dict,
    ):
        raise ValueError(
            "Metadata Wylyn3D absente"
        )

    # Nouveau format compact deja en place :
    # W3|marque|matiere|couleur|00581g
    first_is_phone = (
        len(records) >= 2
        and
        records[0]["tnf"] == 0x01
        and
        records[0]["type"] == b"T"
        and
        records[0]["payload"].startswith(
            _WEIGHT_PHONE_LANG + b"W3|"
        )
        and
        records[0]["payload"].count(
            b"|"
        ) == 4
        and
        records[0]["payload"].endswith(
            b"g"
        )
    )

    if first_is_phone:
        # Conserver exactement la taille existante.
        # Ainsi une pesee normale ne deplace pas
        # les records suivants.
        existing_budget = (
            len(records[0]["payload"])
            - len(_WEIGHT_PHONE_LANG)
        )

        target_payload = (
            _weight_phone_payload(
                metadata,
                remaining,
                max_text_bytes=
                    existing_budget,
            )
        )

        target_phone_record = (
            _weight_make_text_record(
                target_payload,
                mb=True,
                me=False,
            )
        )

        old_first = records[0]["raw"]

        if (
            len(old_first)
            ==
            len(target_phone_record)
        ):
            new_message = bytearray(
                message
            )

            new_message[
                0:len(target_phone_record)
            ] = target_phone_record

            new_message = bytes(
                new_message
            )

        else:
            # Cas anormal : repasser par
            # une migration complete.
            first_is_phone = False

    if not first_is_phone:
        # Ancien Text Wylyn3D retire.
        # URI + OpenTag + metadata sont conserves.
        kept = []

        for record in records:
            is_w3_phone_text = (
                record["tnf"] == 0x01
                and
                record["type"] == b"T"
                and
                (
                    record["payload"].startswith(
                        b"\x02frWylyn3D"
                    )
                    or
                    record["payload"].startswith(
                        b"\x02frW3|"
                    )
                )
            )

            if not is_w3_phone_text:
                kept.append(record)

        if not kept:
            raise ValueError(
                "Aucun record statique conserve"
            )

        rebuilt = []

        for index, record in enumerate(
            kept
        ):
            raw_record = bytearray(
                record["raw"]
            )

            # Retire MB et ME.
            raw_record[0] &= ~0xC0

            # Dernier record = fin du message.
            if index == len(kept) - 1:
                raw_record[0] |= 0x40

            rebuilt.append(
                bytes(raw_record)
            )

        static_tail = b"".join(
            rebuilt
        )

        new_message = None

        # Cherche le texte le plus complet
        # qui tient encore avant la page 112.
        for budget in range(
            45,
            11,
            -1,
        ):
            candidate_payload = (
                _weight_phone_payload(
                    metadata,
                    remaining,
                    max_text_bytes=budget,
                )
            )

            candidate_phone = (
                _weight_make_text_record(
                    candidate_payload,
                    mb=True,
                    me=False,
                )
            )

            candidate_message = (
                candidate_phone
                + static_tail
            )

            candidate_tlv = (
                _weight_ndef_wrap(
                    candidate_message
                )
            )

            padded_size = (
                len(candidate_tlv) + 3
            ) // 4 * 4

            if (
                padded_size
                <= MAX_STATIC_BYTES
            ):
                new_message = (
                    candidate_message
                )

                break

        if new_message is None:
            raise ValueError(
                "NDEF trop grand meme apres compactage"
            )

    new_tlv = _weight_ndef_wrap(
        new_message
    )

    padded_size = (
        len(new_tlv) + 3
    ) // 4 * 4

    if padded_size > MAX_STATIC_BYTES:
        raise ValueError(
            "NDEF trop grand pour zone statique"
        )

    updated = bytearray(
        raw
    )

    updated[
        :len(new_tlv)
    ] = new_tlv

    old_tlv_len = (
        message_end + 1
    )

    if (
        len(new_tlv)
        < old_tlv_len
    ):
        updated[
            len(new_tlv):
            old_tlv_len
        ] = (
            b"\x00"
            *
            (
                old_tlv_len
                - len(new_tlv)
            )
        )

    changed = [
        index
        for index, (
            before,
            after,
        )
        in enumerate(
            zip(
                raw,
                updated,
            )
        )
        if before != after
    ]

    if not changed:
        return None

    byte_start = (
        changed[0] // 4
    ) * 4

    byte_end = (
        (
            changed[-1] + 4
        )
        // 4
    ) * 4

    start_page = (
        4
        + byte_start // 4
    )

    end_page = (
        4
        + byte_end // 4
        - 1
    )

    if (
        start_page < 4
        or
        end_page > 111
        or
        end_page < start_page
    ):
        raise ValueError(
            "Patch NDEF hors zone"
        )

    return (
        start_page,
        end_page,
        bytes(
            updated[
                byte_start:
                byte_end
            ]
        ),
    )



class Service:
    def __init__(self, namespace):
        self.g = namespace
        self.lock = asyncio.Lock()
        self.api_spec = None
        self.recovery_status = {
            'running': False,
            'last_run_at': None,
            'last_error': None,
            'result': None,
        }
        with self.db() as c:
            c.executescript('''
            CREATE TABLE IF NOT EXISTS w3_nfc_1831_tx (
                uid TEXT PRIMARY KEY, spool_id INTEGER NOT NULL, side TEXT NOT NULL,
                owners TEXT NOT NULL, consent INTEGER NOT NULL DEFAULT 0,
                token TEXT NOT NULL, image TEXT, verified INTEGER NOT NULL DEFAULT 0,
                state TEXT NOT NULL DEFAULT 'prepared', updated_at REAL NOT NULL
            );
            CREATE TABLE IF NOT EXISTS w3_nfc_1831_plans (
                token TEXT PRIMARY KEY, spool_id INTEGER NOT NULL,
                pair TEXT NOT NULL, owners TEXT NOT NULL, expires REAL NOT NULL,
                confirmed INTEGER NOT NULL DEFAULT 0
            );
            CREATE TABLE IF NOT EXISTS w3_nfc_1831_weights (
                revision INTEGER PRIMARY KEY AUTOINCREMENT, event_id TEXT UNIQUE NOT NULL,
                fingerprint TEXT NOT NULL, spool_id INTEGER NOT NULL,
                left_uid TEXT NOT NULL, right_uid TEXT NOT NULL,
                gross INTEGER NOT NULL, tare INTEGER NOT NULL, remaining INTEGER NOT NULL,
                wanted_used REAL NOT NULL, status TEXT NOT NULL,
                left_verified INTEGER NOT NULL DEFAULT 0,
                right_verified INTEGER NOT NULL DEFAULT 0, created_at REAL NOT NULL
            );
            ''')
        # R2: tables are present even before the FastAPI startup callback.
        with self.db() as c:
            _w3_uid_guard.ensure_tables(c)

    def db(self):
        return self.g['connect_db']()

    def uid(self, value):
        try:
            uid = self.g['normalize_uid'](value)
        except (ValueError, TypeError, AttributeError):
            fail(422, 'UID invalide.')
        if len(uid) != 14:
            fail(422, 'Un NTAG215 de 7 octets est requis.')
        return uid

    def pair(self, payload):
        left, right = self.uid(payload.get('left_uid')), self.uid(payload.get('right_uid'))
        if left == right:
            fail(409, 'Meme UID des deux cotes.')
        return {'left': left, 'right': right}

    def pending(self, spool):
        pending = self.g['_w3_pending_write_payload_dict']()
        if not pending or int(pending.get('spool_id') or 0) != spool:
            fail(409, 'La session NFC a change. Aucun tag ne sera ecrit.')
        return pending

    def tx(self, uid):
        with self.db() as c:
            row = c.execute('SELECT * FROM w3_nfc_1831_tx WHERE uid=? AND state=?', (uid, 'prepared')).fetchone()
        return dict(row) if row else None

    async def spools(self):
        data = await self.g['bambuddy_get'](['/api/v1/inventory/spools?include_archived=true'])
        result = self.g['_w3_spool_list_safety'](data)
        if not isinstance(result, list):
            fail(502, 'Inventaire Bambuddy illisible.')
        return result

    async def owners(self, uid):
        owners = set()
        local = self.g['resolve_uid'](uid)
        if local:
            owners.add(int(local['spool_id']))
        for spool in await self.spools():
            raw = spool.get('tag_uid')
            if raw and self.g['normalize_uid'](raw) == uid:
                owners.add(int(spool['id']))
        return sorted(owners)

    async def api(self):
        if self.api_spec is None:
            # Lire l'API de la version installee, pas celle d'une version supposee.
            self.api_spec = await self.g['bambuddy_get'](['/openapi.json'])
        if not isinstance(self.api_spec, dict) or 'paths' not in self.api_spec:
            fail(503, 'Description API Bambuddy absente. Mise a jour suspendue.')
        return self.api_spec

    async def fields(self, path, method):
        spec = await self.api()
        op = spec['paths'].get(path, {}).get(method.lower())
        if not op:
            return {}
        schema = op.get('requestBody', {}).get('content', {}).get('application/json', {}).get('schema', {})
        while '$ref' in schema:
            schema = spec['components']['schemas'][schema['$ref'].rsplit('/', 1)[1]]
        return schema.get('properties', {})

    async def check_native_clear(self):
        spec = await self.api()
        if 'delete' in spec['paths'].get('/api/v1/inventory/spools/{spool_id}/tag', {}):
            return 'delete'
        fields = await self.fields('/api/v1/inventory/spools/{spool_id}', 'patch')
        field = fields.get('tag_uid', {})
        if field.get('nullable') or any(x.get('type') == 'null' for x in field.get('anyOf', [])):
            return 'patch'
        fail(503, 'Cette version Bambuddy ne permet pas de liberer le tag. Recyclage suspendu.')

    async def plan(self, payload):
        pair = self.pair(payload)
        spool = int(payload.get('spool_id') or 0)
        self.pending(spool)
        session = self.g['_w3_dual_session'](spool)
        if session['left_verified'] or session['right_verified']:
            fail(409, 'Une ecriture a deja commence. Terminer cette session avec les memes tags.')
        owners = {side: await self.owners(uid) for side, uid in pair.items()}
        for side, uid in pair.items():
            tx = self.tx(uid)
            if tx and (tx['spool_id'] != spool or tx['side'] != side or tx['image']):
                fail(409, 'Tag reserve par une ecriture inachevee.')
        if any(owner != spool for values in owners.values() for owner in values):
            await self.check_native_clear()
        labels = []
        for old in sorted({x for values in owners.values() for x in values if x != spool}):
            obj = await self.g['_w3_get_spool'](old)

            # tray_uuid est uniquement informatif.
            # Il ne prouve pas que la bobine est physiquement
            # presente dans un AMS et ne bloque donc pas le recyclage.

            labels.append(f"#{old} {obj.get('brand') or ''} {obj.get('material') or ''} {obj.get('color_name') or ''}".strip())
        message = ('Ancienne bobine : ' + ', '.join(labels) + '\n' if labels else '') + f'Nouvelle bobine : #{spool}\nLes anciennes fiches et leur historique restent conserves.'
        token = secrets.token_hex(16)
        with self.db() as c:
            c.execute('INSERT INTO w3_nfc_1831_plans VALUES(?,?,?,?,?,0)',
                      (token, spool, json.dumps(pair, sort_keys=True), json.dumps(owners, sort_keys=True), time.time() + 120))
        return {'plan_token': token, 'spool_id': spool, 'message': message}

    async def confirm(self, payload):
        token = str(payload.get('plan_token') or '')
        with self.db() as c:
            row = c.execute('SELECT * FROM w3_nfc_1831_plans WHERE token=?', (token,)).fetchone()
        if not row:
            fail(409, 'Confirmation inconnue.')
        spool, pair, owners = row['spool_id'], json.loads(row['pair']), json.loads(row['owners'])
        self.pending(spool)
        if row['confirmed']:
            return {'confirmed': True, 'spool_id': spool}
        if row['expires'] < time.time():
            fail(409, 'Confirmation expiree. Replacer les tags.')
        for side, uid in pair.items():
            if await self.owners(uid) != owners[side]:
                fail(409, 'Association modifiee depuis la confirmation.')
        with self.db() as c:
            c.execute('BEGIN IMMEDIATE')
            for side, uid in pair.items():
                _w3_uid_guard.assert_not_releasing(c, uid)
                if _w3_uid_guard._active_write_lease(c, uid):
                    fail(409, 'Ecriture NFC concurrente deja reservee sur ce tag.')
                tx = c.execute("SELECT * FROM w3_nfc_1831_tx WHERE uid=? AND state='prepared'", (uid,)).fetchone()
                if tx and (tx['spool_id'] != spool or tx['side'] != side or tx['image']):
                    fail(409, 'Le tag a ete reserve entre-temps.')
                c.execute('INSERT OR REPLACE INTO w3_nfc_1831_tx VALUES(?,?,?,?,?,?,NULL,0,?,?)',
                          (uid, spool, side, json.dumps(owners[side]), 1, secrets.token_hex(16), 'prepared', time.time()))
            c.execute('UPDATE w3_nfc_1831_plans SET confirmed=1 WHERE token=?', (token,))
        return {'confirmed': True, 'spool_id': spool}

    async def rollback_recycle_create(self, spool):
        # Un rollback destructif n'est permis que tant qu'aucune
        # écriture physique n'a commencé.
        with self.db() as c:
            session = c.execute(
                '''
                SELECT left_verified, right_verified
                FROM dual_tag_write_sessions
                WHERE spool_id=?
                ''',
                (spool,),
            ).fetchone()

            started_tx = c.execute(
                '''
                SELECT COUNT(*)
                FROM w3_nfc_1831_tx
                WHERE spool_id=?
                  AND state='prepared'
                  AND (image IS NOT NULL OR verified=1)
                ''',
                (spool,),
            ).fetchone()[0]

        if (
            started_tx
            or (
                session
                and (
                    session['left_verified']
                    or session['right_verified']
                )
            )
        ):
            return {
                'rolled_back': False,
                'reason': (
                    'Une ecriture NFC physique a deja commence. '
                    'La session est conservee pour reprise.'
                ),
            }

        try:
            await self.g['bambuddy_request'](
                'POST',
                (
                    '/api/v1/spoolbuddy/devices/'
                    f"{self.g['SPOOLBUDDY_DEVICE_ID']}/cancel-write"
                ),
            )
        except Exception as exc:
            return {
                'rolled_back': False,
                'reason': (
                    'Impossible d annuler le write_tag Bambuddy : '
                    f'{exc}'
                ),
            }

        try:
            await self.g['bambuddy_request'](
                'DELETE',
                f'/api/v1/inventory/spools/{spool}',
            )
        except Exception as exc:
            return {
                'rolled_back': False,
                'reason': (
                    'write_tag annule mais suppression de la '
                    f'bobine #{spool} impossible : {exc}'
                ),
            }

        with self.db() as c:
            c.execute(
                'DELETE FROM w3_nfc_1831_plans WHERE spool_id=?',
                (spool,),
            )
            c.execute(
                '''
                DELETE FROM w3_nfc_1831_tx
                WHERE spool_id=? AND state='prepared'
                ''',
                (spool,),
            )
            c.execute(
                '''
                DELETE FROM dual_tag_write_sessions
                WHERE spool_id=?
                ''',
                (spool,),
            )
            c.execute(
                'DELETE FROM tag_aliases WHERE spool_id=?',
                (spool,),
            )

        pending = self.g['_w3_pending_write_payload_dict']()

        if (
            pending
            and int(pending.get('spool_id') or 0) == spool
        ):
            self.g['native_status']['pending_command'] = None
            self.g['native_status']['pending_write_payload'] = None

        return {
            'rolled_back': True,
            'spool_id': spool,
        }

    async def recycle_create(self, payload):
        pair = self.pair(payload)

        # Le parcours "recharge" ne recycle qu'une paire déjà connue
        # et appartenant à une seule et même ancienne bobine.
        owners = {
            side: await self.owners(uid)
            for side, uid in pair.items()
        }

        if (
            len(owners['left']) != 1
            or owners['left'] != owners['right']
        ):
            fail(
                409,
                'La paire NFC ne correspond pas a une seule '
                'bobine existante. Recyclage suspendu.'
            )

        old_spool = int(owners['left'][0])

        if self.g['_w3_pending_write_payload_dict']():
            fail(
                409,
                'Un encodage NFC est deja en cours.'
            )

        # Vérifie notamment que Bambuddy sait libérer l'ancien tag
        # avant de créer une nouvelle fiche.
        await self.check_native_clear()

        spool_payload = payload.get('spool')

        if not isinstance(spool_payload, dict):
            fail(
                422,
                'Les donnees de la nouvelle bobine sont requises.'
            )

        create_payload = dict(spool_payload)

        # Ces deux options sont imposées par le Bridge :
        # les anciens UID ne sont jamais associés lors de la création,
        # mais le write_tag de la nouvelle bobine est immédiatement armé.
        create_payload['associate_detected_tags'] = False
        create_payload['queue_nfc_write'] = True

        try:
            quick_input = self.g['QuickSpoolCreateInput'](
                **create_payload
            )
        except Exception as exc:
            fail(
                422,
                f'Donnees de nouvelle bobine invalides : {exc}'
            )

        created = await self.g['quick_create_spool'](
            quick_input
        )

        new_spool = int(created['spool_id'])

        try:
            # quick_create_spool() a deja demande le write_tag a
            # Bambuddy, mais native_status n'est mis a jour que par
            # le heartbeat. On attend donc explicitement que CETTE
            # nouvelle bobine devienne la commande pending visible.
            heartbeat_s = max(
                1,
                int(
                    self.g.get(
                        'SPOOLBUDDY_HEARTBEAT_SECONDS',
                        5,
                    )
                ),
            )
            pending_timeout_s = (
                heartbeat_s * 2 + 2
            )
            deadline = (
                time.monotonic()
                + pending_timeout_s
            )

            while True:
                pending = self.g[
                    '_w3_pending_write_payload_dict'
                ]()

                if (
                    pending
                    and int(
                        pending.get('spool_id') or 0
                    ) == new_spool
                ):
                    break

                if time.monotonic() >= deadline:
                    fail(
                        504,
                        (
                            'Bambuddy n a pas publie le '
                            'write_tag de la nouvelle bobine '
                            f'#{new_spool} dans les '
                            f'{pending_timeout_s} secondes.'
                        ),
                    )

                await asyncio.sleep(0.25)

            plan = await self.plan(
                {
                    'spool_id': new_spool,
                    'left_uid': pair['left'],
                    'right_uid': pair['right'],
                }
            )

            confirmed = await self.confirm(
                {
                    'plan_token': plan['plan_token'],
                }
            )

        except Exception as exc:
            rollback = await self.rollback_recycle_create(
                new_spool
            )

            if not rollback.get('rolled_back'):
                fail(
                    502,
                    (
                        'Le recyclage a echoue et le rollback '
                        'automatique est incomplet. '
                        f"Bobine #{new_spool}. "
                        f"Cause initiale : {exc}. "
                        f"Rollback : {rollback.get('reason')}"
                    ),
                )

            raise

        return {
            'status': 'ready',
            'old_spool_id': old_spool,
            'spool_id': new_spool,
            'plan_message': plan['message'],
            'confirmed': bool(
                confirmed.get('confirmed')
            ),
            'nfc_write': created.get('nfc_write'),
        }

    async def guard_job(self, side, uid, spool):
        self.pending(spool)
        uid = self.uid(uid)
        with self.db() as c:
            _w3_uid_guard.assert_not_releasing(c, uid)
        tx = self.tx(uid)
        owners = await self.owners(uid)
        if tx:
            if tx['spool_id'] != spool or tx['side'] != side:
                fail(409, 'Tag reserve par une autre session.')
            allowed = json.loads(tx['owners'])
            if owners != allowed and owners != [spool]:
                fail(409, 'Association UID modifiee. Intervention requise.')
        elif any(owner != spool for owner in owners):
            fail(409, 'Tag deja associe. Confirmer son recyclage.', needs_recycle=True,
                 owner_spool_id=next(owner for owner in owners if owner != spool))
        return owners

    async def issue(self, side, uid, spool, preview):
        uid = self.uid(uid)
        owners = await self.guard_job(side, uid, spool)
        if preview['padded_write_bytes'] > MAX_STATIC_BYTES:
            fail(409, 'NDEF trop grand pour conserver le bloc poids.')
        self.pending(spool)
        image = preview['write_user_data_hex']
        with self.db() as c:
            c.execute('BEGIN IMMEDIATE')
            _w3_uid_guard.assert_not_releasing(c, uid)
            if _w3_uid_guard._active_write_lease(c, uid):
                fail(409, 'Autre ecriture NFC en cours sur ce tag.')
            tx = c.execute(
                "SELECT * FROM w3_nfc_1831_tx WHERE uid=?",
                (uid,),
            ).fetchone()

            if tx and tx['state'] == 'prepared':
                if tx['spool_id'] != spool or tx['side'] != side:
                    fail(409, 'Reservation concurrente.')
                if tx['image'] and tx['image'] != image:
                    fail(409, 'Le produit a change pendant une ecriture. Session suspendue.')
                token = tx['token']
                c.execute(
                    'UPDATE w3_nfc_1831_tx SET image=?,updated_at=? WHERE uid=?',
                    (image, time.time(), uid),
                )

            elif tx and tx['state'] == 'committed':
                if tx['spool_id'] != spool or tx['side'] != side:
                    fail(409, 'Tag associe a une autre transaction NFC.')

                # Mise a jour silencieuse d'un tag deja valide :
                # conserver owners + consent afin que l'historique de
                # recyclage reste rejouable et idempotent.
                token = secrets.token_hex(16)
                c.execute(
                    '''
                    UPDATE w3_nfc_1831_tx
                    SET token=?,
                        image=?,
                        verified=0,
                        state='prepared',
                        updated_at=?
                    WHERE uid=?
                    ''',
                    (token, image, time.time(), uid),
                )

            elif tx:
                fail(409, 'Etat transaction NFC inattendu.')

            else:
                token = secrets.token_hex(16)
                c.execute(
                    'INSERT INTO w3_nfc_1831_tx VALUES(?,?,?,?,?,?,?,0,?,?)',
                    (
                        uid,
                        spool,
                        side,
                        json.dumps(owners),
                        0,
                        token,
                        image,
                        'prepared',
                        time.time(),
                    ),
                )
        return token

    def conflict_for_mark(self, uid, spool):
        existing = self.g['resolve_uid'](uid)
        tx = self.tx(uid)
        if tx and tx['spool_id'] == spool and tx['image'] and tx['consent']:
            return None
        return existing

    def guard_result(self, payload):
        uid = self.uid(payload.uid)
        tx = self.tx(uid)
        if not tx or tx['spool_id'] != payload.spool_id or tx['side'] != payload.side or not tx['image'] or payload.job_token != tx['token']:
            fail(409, 'Resultat NFC sans job autorise correspondant.')
        if payload.success:
            with self.db() as c:
                c.execute('UPDATE w3_nfc_1831_tx SET verified=1,updated_at=? WHERE uid=?', (time.time(), uid))


    async def before_commit(
        self,
        spool_id,
        left_uid,
        right_uid,
    ):
        session = self.g['_w3_dual_session'](
            spool_id
        )

        required_tags = int(
            session.get('required_tags') or 2
        )

        pairs = [
            (side, uid)
            for side, uid in (
                ('left', left_uid),
                ('right', right_uid),
            )
            if uid
        ]

        if len(pairs) != required_tags:
            fail(
                409,
                (
                    f'{required_tags} preuve(s) physique(s) '
                    f'autorisee(s) requise(s).'
                )
            )

        if required_tags == 1:
            primary_side = session.get(
                'primary_side'
            )

            if (
                primary_side not in ('left', 'right')
                or pairs[0][0] != primary_side
            ):
                fail(
                    409,
                    'Lecteur primaire 1-tag incoherent.'
                )

        elif required_tags != 2:
            fail(500, 'required_tags invalide.')

        for side, uid in pairs:
            tx = self.tx(uid)

            if (
                not tx
                or tx['spool_id'] != spool_id
                or tx['side'] != side
                or not tx['verified']
            ):
                fail(
                    409,
                    'Preuve physique NFC autorisee manquante.'
                )

            owners = await self.owners(uid)

            if (
                owners != json.loads(tx['owners'])
                and owners != [spool_id]
                and owners
            ):
                fail(
                    409,
                    'Association modifiee pendant la session.'
                )

            for old in json.loads(tx['owners']):
                if old == spool_id:
                    continue

                if not tx['consent']:
                    fail(
                        409,
                        'Recyclage non confirme.'
                    )

                old_spool = await self.g[
                    '_w3_get_spool'
                ](old)

                raw_tag_uid = old_spool.get(
                    'tag_uid'
                )

                if (
                    raw_tag_uid
                    and self.g['normalize_uid'](
                        raw_tag_uid
                    ) == uid
                ):
                    method = (
                        await self.check_native_clear()
                    )

                    if method == 'delete':
                        await self.g[
                            'bambuddy_request'
                        ](
                            'DELETE',
                            (
                                '/api/v1/inventory/'
                                f'spools/{old}/tag'
                            ),
                        )
                    else:
                        await self.g[
                            'bambuddy_request'
                        ](
                            'PATCH',
                            (
                                '/api/v1/inventory/'
                                f'spools/{old}'
                            ),
                            {
                                'tag_uid': None,
                            },
                        )

                    reread = await self.g[
                        '_w3_get_spool'
                    ](old)

                    if reread.get('tag_uid'):
                        fail(
                            502,
                            (
                                "Bambuddy n'a pas libere "
                                "l'ancien tag. "
                                "Session a reprendre."
                            )
                        )

    def recycled_owner_ids(self, spool):
        # Les anciens proprietaires restent inscrits dans les transactions
        # NFC meme apres leur passage de prepared a committed. Cela rend la
        # finalisation Bambuddy idempotente et rejouable apres un redemarrage.
        with self.db() as c:
            rows = c.execute(
                """
                SELECT owners
                FROM w3_nfc_1831_tx
                WHERE spool_id = ?
                  AND verified = 1
                  AND consent = 1
                  AND state IN ('prepared', 'committed')
                """,
                (spool,),
            ).fetchall()

        owners = set()

        for row in rows:
            try:
                values = json.loads(row['owners'])
            except (TypeError, ValueError, json.JSONDecodeError):
                fail(500, 'Historique des proprietaires NFC illisible.')

            if not isinstance(values, list):
                fail(500, 'Historique des proprietaires NFC invalide.')

            for old in values:
                try:
                    old_id = int(old)
                except (TypeError, ValueError):
                    fail(500, 'Identifiant ancienne bobine invalide.')

                if old_id > 0 and old_id != spool:
                    owners.add(old_id)

        return sorted(owners)

    async def finalize_recycled_owners(self, spool):
        old_ids = self.recycled_owner_ids(spool)
        results = []
        changed_any = False

        for old_id in old_ids:
            old_spool = await self.g['_w3_get_spool'](old_id)
            changed = False

            try:
                nominal = float(old_spool['label_weight'])
            except (KeyError, TypeError, ValueError):
                fail(
                    502,
                    f'Bobine #{old_id}: poids nominal Bambuddy invalide.'
                )

            if nominal <= 0:
                fail(
                    502,
                    f'Bobine #{old_id}: poids nominal Bambuddy invalide.'
                )

            # Une bobine dont les tags viennent d'etre recycles est
            # physiquement terminee : son inventaire doit finir a 0 g.
            if abs(float(old_spool.get('weight_used') or 0.0) - nominal) > 0.001:
                await self.g['bambuddy_request'](
                    'PATCH',
                    f'/api/v1/inventory/spools/{old_id}',
                    {'weight_used': nominal},
                )
                changed = True
                old_spool = await self.g['_w3_get_spool'](old_id)

            if self.g['_w3_remaining_grams'](old_spool) > 0.001:
                fail(
                    502,
                    f'Bobine #{old_id}: Bambuddy ne confirme pas 0 g restant.'
                )

            if not old_spool.get('archived_at'):
                await self.g['bambuddy_request'](
                    'POST',
                    f'/api/v1/inventory/spools/{old_id}/archive',
                )
                changed = True
                old_spool = await self.g['_w3_get_spool'](old_id)

            if not old_spool.get('archived_at'):
                fail(
                    502,
                    f'Bobine #{old_id}: archivage Bambuddy non confirme.'
                )

            changed_any = changed_any or changed
            results.append(
                {
                    'spool_id': old_id,
                    'remaining_g': self.g['_w3_remaining_grams'](old_spool),
                    'archived': True,
                    'changed': changed,
                }
            )

        return {
            'status': 'complete',
            'new_spool_id': spool,
            'old_spools': results,
            'changed': changed_any,
        }

    def _repair_dual_session_from_tx(self, spool, rows, completed=False):
        by_side = {str(row['side']): row for row in rows}
        left = by_side.get('left')
        right = by_side.get('right')
        if not left or not right:
            return False

        self.g['_w3_ensure_dual_table']()
        expected = {
            'left_uid': str(left['uid']),
            'left_verified': 1 if left['verified'] else 0,
            'right_uid': str(right['uid']),
            'right_verified': 1 if right['verified'] else 0,
            'completed': 1 if completed else 0,
        }

        with self.db() as c:
            current = c.execute(
                """
                SELECT left_uid, left_verified,
                       right_uid, right_verified, completed
                FROM dual_tag_write_sessions
                WHERE spool_id = ?
                """,
                (spool,),
            ).fetchone()

            if current is not None:
                actual = {
                    'left_uid': str(current['left_uid'] or ''),
                    'left_verified': int(current['left_verified'] or 0),
                    'right_uid': str(current['right_uid'] or ''),
                    'right_verified': int(current['right_verified'] or 0),
                    'completed': int(current['completed'] or 0),
                }
                if all(actual[k] == v for k, v in expected.items()):
                    return False

            now = self.g['utc_now']()
            c.execute(
                """
                INSERT INTO dual_tag_write_sessions (
                    spool_id, left_uid, left_verified,
                    right_uid, right_verified,
                    completed, updated_at
                )
                VALUES (?, ?, ?, ?, ?, ?, ?)
                ON CONFLICT(spool_id) DO UPDATE SET
                    left_uid=excluded.left_uid,
                    left_verified=MAX(
                        dual_tag_write_sessions.left_verified,
                        excluded.left_verified
                    ),
                    right_uid=excluded.right_uid,
                    right_verified=MAX(
                        dual_tag_write_sessions.right_verified,
                        excluded.right_verified
                    ),
                    completed=MAX(
                        dual_tag_write_sessions.completed,
                        excluded.completed
                    ),
                    updated_at=excluded.updated_at
                """,
                (
                    spool,
                    expected['left_uid'],
                    expected['left_verified'],
                    expected['right_uid'],
                    expected['right_verified'],
                    expected['completed'],
                    now,
                ),
            )
            c.commit()

        return True

    async def recovery_audit(self):
        """Reprend seulement les états dont les preuves sont suffisantes.

        Les cas ambigus restent intacts et sont signalés. Aucune écriture NFC
        physique n'est lancée depuis cet audit.
        """
        self.recovery_status['running'] = True
        self.recovery_status['last_error'] = None
        started_at = self.g['utc_now']()

        result = {
            'started_at': started_at,
            'committed_sessions_repaired': [],
            'prepared_sessions_completed': [],
            'recycled_spools_finalized': [],
            'needs_physical_resume': [],
            'needs_finalize_resume': [],
            'pending_weight_events': [],
            'pending_weight_recovered': [],
            'pending_weight_conflicts': [],
            'errors': [],
        }

        try:
            self.g['_w3_ensure_dual_table']()

            with self.db() as c:
                spool_rows = c.execute(
                    """
                    SELECT DISTINCT spool_id
                    FROM w3_nfc_1831_tx
                    WHERE state IN ('prepared', 'committed')
                    ORDER BY spool_id
                    """
                ).fetchall()

            for spool_row in spool_rows:
                spool = int(spool_row['spool_id'])

                with self.db() as c:
                    rows = c.execute(
                        """
                        SELECT uid, spool_id, side, owners, consent,
                               verified, state, updated_at
                        FROM w3_nfc_1831_tx
                        WHERE spool_id=?
                          AND state IN ('prepared', 'committed')
                        ORDER BY side, uid
                        """,
                        (spool,),
                    ).fetchall()

                committed = [row for row in rows if row['state'] == 'committed']
                prepared = [row for row in rows if row['state'] == 'prepared']

                def latest_by_side(items):
                    latest = {}
                    for row in items:
                        side = str(row['side'])
                        if side not in ('left', 'right'):
                            continue
                        previous = latest.get(side)
                        if previous is None or float(row['updated_at']) > float(previous['updated_at']):
                            latest[side] = row
                    return list(latest.values())

                # Une session prepared est toujours plus récente/active qu'un
                # ancien commit conservé pour la même bobine.
                prepared_current = latest_by_side(prepared)
                committed_current = latest_by_side(committed)

                # Deux preuves physiques existent mais le dernier commit n'a
                # peut-être pas eu le temps d'être écrit. On ne le termine que
                # si Bambuddy confirme déjà le tag principal de la nouvelle bobine.
                if (
                    prepared
                    and len(prepared_current) == 2
                    and {str(row['side']) for row in prepared_current} == {'left', 'right'}
                    and all(int(row['verified']) == 1 for row in prepared_current)
                ):
                    try:
                        self._repair_dual_session_from_tx(
                            spool, prepared_current, completed=False
                        )
                        by_side = {str(row['side']): row for row in prepared_current}
                        left_uid = str(by_side['left']['uid'])
                        right_uid = str(by_side['right']['uid'])
                        authoritative = await self.g['_w3_get_spool'](spool)
                        primary = authoritative.get('tag_uid')

                        if (
                            primary
                            and self.g['normalize_uid'](primary) == left_uid
                        ):
                            # Répare aussi les alias/cache locaux si le crash est
                            # arrivé après l'ACK Bambuddy mais avant le commit Bridge.
                            await self.g['_w3_rebind_verified_dual_tags'](
                                spool_id=spool,
                                left_uid=left_uid,
                                right_uid=right_uid,
                            )
                            await self.complete(spool)
                            self._repair_dual_session_from_tx(
                                spool, prepared_current, completed=True
                            )
                            result['prepared_sessions_completed'].append(spool)
                            finalized = await self.finalize_recycled_owners(spool)
                            if finalized.get('changed'):
                                result['recycled_spools_finalized'].append(finalized)
                        else:
                            result['needs_finalize_resume'].append({
                                'spool_id': spool,
                                'reason': 'bambuddy_primary_tag_not_confirmed',
                            })
                    except Exception as exc:
                        result['errors'].append({
                            'spool_id': spool,
                            'phase': 'prepared_finalize',
                            'error': str(exc),
                        })
                    continue

                # Sans session prepared active, un commit autoritatif avec deux
                # preuves physiques suffit pour réparer l'état UI local et
                # terminer l'ancienne bobine.
                if (
                    not prepared
                    and len(committed_current) == 2
                    and {str(row['side']) for row in committed_current} == {'left', 'right'}
                    and all(int(row['verified']) == 1 for row in committed_current)
                ):
                    try:
                        repaired = self._repair_dual_session_from_tx(
                            spool, committed_current, completed=True
                        )
                        if repaired:
                            result['committed_sessions_repaired'].append(spool)

                        finalized = await self.finalize_recycled_owners(spool)
                        if finalized.get('changed'):
                            result['recycled_spools_finalized'].append(finalized)
                    except Exception as exc:
                        result['errors'].append({
                            'spool_id': spool,
                            'phase': 'committed_finalize',
                            'error': str(exc),
                        })
                    continue

                if prepared:
                    result['needs_physical_resume'].append({
                        'spool_id': spool,
                        'verified_sides': sorted(
                            str(row['side'])
                            for row in prepared
                            if int(row['verified']) == 1
                        ),
                        'prepared_count': len(prepared),
                    })

            # Une mesure reçue par le Bridge avant un crash est durable.
            # Elle n'est rejouée que si elle est toujours la plus récente pour
            # la bobine et si Bambuddy n'a pas été modifié après sa création.
            with self.db() as c:
                pending_weights = c.execute(
                    """
                    SELECT revision, event_id, spool_id, gross, tare, remaining,
                           wanted_used, created_at
                    FROM w3_nfc_1831_weights
                    WHERE status='pending_bambuddy'
                    ORDER BY revision
                    """
                ).fetchall()

            result['pending_weight_events'] = [dict(row) for row in pending_weights]

            for row in pending_weights:
                revision = int(row['revision'])
                spool_id = int(row['spool_id'])

                with self.db() as c:
                    latest = c.execute(
                        "SELECT MAX(revision) FROM w3_nfc_1831_weights WHERE spool_id=?",
                        (spool_id,),
                    ).fetchone()[0]

                if int(latest or 0) != revision:
                    with self.db() as c:
                        c.execute(
                            "UPDATE w3_nfc_1831_weights SET status='superseded' WHERE revision=? AND status='pending_bambuddy'",
                            (revision,),
                        )
                        c.commit()
                    continue

                try:
                    fresh = await self.g['_w3_get_spool'](spool_id)
                    if fresh.get('archived_at'):
                        result['pending_weight_conflicts'].append({
                            'revision': revision,
                            'spool_id': spool_id,
                            'reason': 'spool_archived',
                        })
                        continue

                    current_used = float(fresh.get('weight_used') or 0.0)
                    wanted_used = float(row['wanted_used'])
                    expected_nominal = wanted_used + float(row['remaining'])
                    current_nominal = float(fresh.get('label_weight') or 0.0)
                    current_tare = float(fresh.get('core_weight') or 0.0)

                    if abs(current_used - wanted_used) <= 1.0:
                        with self.db() as c:
                            c.execute(
                                "UPDATE w3_nfc_1831_weights SET status='ready',remaining=? WHERE revision=?",
                                (round(self.g['_w3_remaining_grams'](fresh)), revision),
                            )
                            c.commit()
                        result['pending_weight_recovered'].append({
                            'revision': revision,
                            'spool_id': spool_id,
                            'mode': 'already_applied',
                        })
                        continue

                    if (
                        abs(current_nominal - expected_nominal) > 1.0
                        or abs(current_tare - float(row['tare'])) > 1.0
                    ):
                        result['pending_weight_conflicts'].append({
                            'revision': revision,
                            'spool_id': spool_id,
                            'reason': 'spool_geometry_changed',
                        })
                        continue

                    updated_raw = fresh.get('updated_at')
                    updated_ts = None
                    if updated_raw:
                        try:
                            dt = datetime.fromisoformat(str(updated_raw).replace('Z', '+00:00'))
                            if dt.tzinfo is None:
                                dt = dt.replace(tzinfo=timezone.utc)
                            updated_ts = dt.timestamp()
                        except (TypeError, ValueError):
                            updated_ts = None

                    # Sans horodatage exploitable, rester conservateur. Si
                    # Bambuddy a changé après la mesure, ne jamais écraser ce
                    # nouvel état avec une mesure ancienne.
                    if updated_ts is None or updated_ts > float(row['created_at']) + 2.0:
                        result['pending_weight_conflicts'].append({
                            'revision': revision,
                            'spool_id': spool_id,
                            'reason': 'bambuddy_changed_after_measurement',
                        })
                        continue

                    native_weight = '/api/v1/spoolbuddy/scale/update-spool-weight'
                    spec = await self.api()
                    if 'post' not in spec['paths'].get(native_weight, {}):
                        result['pending_weight_conflicts'].append({
                            'revision': revision,
                            'spool_id': spool_id,
                            'reason': 'native_weight_endpoint_missing',
                        })
                        continue

                    await self.g['bambuddy_request'](
                        'POST',
                        native_weight,
                        {'spool_id': spool_id, 'weight_grams': int(row['gross'])},
                    )
                    reread = await self.g['_w3_get_spool'](spool_id)
                    if abs(float(reread.get('weight_used') or 0.0) - wanted_used) > 1.0:
                        raise RuntimeError('Bambuddy ne confirme pas la reprise de pesee.')

                    with self.db() as c:
                        c.execute(
                            "UPDATE w3_nfc_1831_weights SET status='ready',remaining=? WHERE revision=?",
                            (round(self.g['_w3_remaining_grams'](reread)), revision),
                        )
                        c.commit()

                    result['pending_weight_recovered'].append({
                        'revision': revision,
                        'spool_id': spool_id,
                        'mode': 'replayed',
                    })
                except Exception as exc:
                    result['errors'].append({
                        'revision': revision,
                        'spool_id': spool_id,
                        'phase': 'pending_weight_recovery',
                        'error': str(exc),
                    })

            result['finished_at'] = self.g['utc_now']()
            self.recovery_status['last_run_at'] = result['finished_at']
            self.recovery_status['result'] = result
            return result

        except Exception as exc:
            self.recovery_status['last_error'] = str(exc)
            raise
        finally:
            self.recovery_status['running'] = False


    async def complete(self, spool):
        session = self.g[
            '_w3_dual_session'
        ](spool)

        required_tags = int(
            session.get('required_tags') or 2
        )

        if required_tags == 1:
            primary_side = session.get(
                'primary_side'
            )

            if primary_side not in (
                'left',
                'right',
            ):
                fail(
                    409,
                    'Lecteur primaire 1-tag absent.'
                )

            primary_uid = session.get(
                f'{primary_side}_uid'
            )

        elif required_tags == 2:
            primary_side = 'left'
            primary_uid = session.get(
                'left_uid'
            )

        else:
            fail(500, 'required_tags invalide.')

        if not primary_uid:
            fail(
                409,
                'UID primaire verifie absent.'
            )

        authoritative = await self.g[
            '_w3_get_spool'
        ](spool)

        authoritative_uid = (
            authoritative.get('tag_uid')
        )

        if (
            not authoritative_uid
            or self.g['normalize_uid'](
                authoritative_uid
            ) != primary_uid
        ):
            fail(
                502,
                (
                    'Bambuddy ne confirme pas encore '
                    'le tag principal. '
                    'Finalisation a reprendre.'
                )
            )

        try:
            authoritative_tare = int(
                authoritative['core_weight']
            )

            authoritative_remaining = round(
                self.g['_w3_remaining_grams'](
                    authoritative
                )
            )

        except (
            KeyError,
            TypeError,
            ValueError,
        ):
            authoritative_tare = None
            authoritative_remaining = None

        with self.db() as c:
            c.execute(
                "UPDATE w3_nfc_1831_tx "
                "SET state='committed',updated_at=? "
                "WHERE spool_id=? AND state='prepared'",
                (
                    time.time(),
                    spool,
                ),
            )

            # Une ancienne metadata ne doit pas contaminer
            # l'image de la nouvelle bobine.
            c.execute(
                'DELETE FROM w3_tag_metadata '
                'WHERE uid IN ('
                'SELECT uid FROM w3_nfc_1831_tx '
                'WHERE spool_id=?'
                ') '
                'AND spool_id<>?',
                (
                    spool,
                    spool,
                ),
            )

            # Une revision de poids historique est une preuve
            # DUALE. On ne la marque donc jamais comme totalement
            # verifiee apres une ecriture a un seul tag.
            if required_tags == 2:
                weight_row = c.execute(
                    """
                    SELECT revision,
                           left_uid,
                           right_uid,
                           tare,
                           remaining
                    FROM w3_nfc_1831_weights
                    WHERE spool_id = ?
                      AND status = 'ready'
                    ORDER BY revision DESC
                    LIMIT 1
                    """,
                    (spool,),
                ).fetchone()

                if (
                    weight_row is not None
                    and authoritative_tare is not None
                    and authoritative_remaining is not None
                    and weight_row['left_uid']
                        == session['left_uid']
                    and weight_row['right_uid']
                        == session['right_uid']
                    and int(weight_row['tare'])
                        == authoritative_tare
                    and int(weight_row['remaining'])
                        == authoritative_remaining
                ):
                    c.execute(
                        """
                        UPDATE w3_nfc_1831_weights
                        SET
                            left_verified = 1,
                            right_verified = 1
                        WHERE revision = ?
                        """,
                        (
                            weight_row['revision'],
                        ),
                    )

                    print(
                        "[W3 NFC] revision poids "
                        "verifiee par ecriture duale "
                        f"spool={spool} "
                        "revision="
                        f"{weight_row['revision']}"
                    )

    async def measure(self, payload):
        pair = self.pair(payload)
        if payload.get('stable') is not True:
            fail(422, 'Mesure instable.')
        event = str(payload.get('event_id') or '')
        if not 8 <= len(event) <= 100:
            fail(422, 'Identifiant de mesure invalide.')
        raw = payload.get('gross_weight_g')
        if isinstance(raw, bool) or not isinstance(raw, (float, int)) or not math.isfinite(raw) or not 30 <= raw <= 5000:
            fail(422, 'Poids brut invalide.')
        gross = round(raw)
        local = [self.g['resolve_uid'](uid) for uid in pair.values()]
        if any(not x for x in local) or len({x['spool_id'] for x in local}) != 1:
            fail(409, 'La paire ne correspond pas a une bobine connue.')
        spool_id = int(local[0]['spool_id'])
        for side in pair:
            self.check_tag_image(payload.get(f'{side}_tag_image_hex', ''), spool_id)
        if self.g['_w3_pending_write_payload_dict']() or any(self.tx(uid) for uid in pair.values()):
            fail(409, 'Un encodage est en cours. Pesee suspendue.')
        for uid in pair.values():
            if await self.owners(uid) != [spool_id]:
                fail(409, 'Bridge et Bambuddy ne concordent pas sur les UID.')
        spool = await self.g['_w3_get_spool'](spool_id)
        if spool.get('archived_at'):
            fail(409, 'Bobine archivee.')
        # Pas de tare supposee : le poids de la bobine est pris dans Bambuddy.
        try:
            tare, nominal = int(spool['core_weight']), int(spool['label_weight'])
        except (KeyError, TypeError, ValueError):
            fail(409, 'Poids de bobine vide ou nominal absent dans Bambuddy.')
        if not 0 <= tare <= gross or not 0 < nominal <= 100000 or gross - tare > nominal + 2:
            fail(409, 'Pesee incoherente avec la bobine. Verifier la tare ou creer un refill.')
        remaining = min(nominal, gross - tare)
        previous_remaining = float(self.g['_w3_remaining_grams'](spool))
        refill_delta = float(self.g.get('W3_IDENTIFY_REFILL_DELTA_G', 50.0))
        if remaining > previous_remaining + refill_delta:
            fail(
                409,
                'Recharge probable : confirmation requise avant mise a jour.',
                needs_recycle=True,
                spool_id=spool_id,
                previous_remaining_g=previous_remaining,
                measured_remaining_g=remaining,
            )
        wanted_used = float(nominal - remaining)
        fingerprint = hashlib.sha256(json.dumps([pair, spool_id, gross], sort_keys=True).encode()).hexdigest()
        with self.db() as c:
            c.execute('BEGIN IMMEDIATE')
            for uid in pair.values():
                _w3_uid_guard.assert_not_releasing(c, uid)
            old = c.execute('SELECT * FROM w3_nfc_1831_weights WHERE event_id=?', (event,)).fetchone()
            if old and old['fingerprint'] != fingerprint:
                fail(409, 'Identifiant de mesure reutilise avec un autre contenu.')
            if old and old['status'] == 'ready':
                return {'bridge_ack': True, 'bambuddy_synced': True, 'spool_id': spool_id, 'revision': old['revision']}
            latest = c.execute("SELECT * FROM w3_nfc_1831_weights WHERE spool_id=? ORDER BY revision DESC LIMIT 1", (spool_id,)).fetchone()
            if old and latest and latest['revision'] > old['revision']:
                fail(409, 'Mesure depassee.')
            if not old and latest and latest['status'] == 'ready' and abs(latest['gross'] - gross) < 2 and latest['tare'] == tare and round(self.g['_w3_remaining_grams'](spool)) == latest['remaining']:
                return {'bridge_ack': True, 'bambuddy_synced': True, 'spool_id': spool_id, 'revision': latest['revision']}
            if not old:
                c.execute('INSERT INTO w3_nfc_1831_weights(event_id,fingerprint,spool_id,left_uid,right_uid,gross,tare,remaining,wanted_used,status,created_at) VALUES(?,?,?,?,?,?,?,?,?,?,?)',
                          (event, fingerprint, spool_id, pair['left'], pair['right'], gross, tare, remaining, wanted_used, 'pending_bambuddy', time.time()))
            # Persist the two UID fences BEFORE contacting Bambuddy.
            event_row = c.execute('SELECT revision FROM w3_nfc_1831_weights WHERE event_id=?', (event,)).fetchone()
            for uid in pair.values():
                _w3_uid_guard.claim_write_lease(c, uid, 'weight_update', spool_id, event_row['revision'])
        # L'endpoint natif balance conserve les compteurs et leur historique.
        spec = await self.api()
        native_weight = '/api/v1/spoolbuddy/scale/update-spool-weight'
        if 'post' not in spec['paths'].get(native_weight, {}):
            fail(503, 'Endpoint natif poids Bambuddy absent. Mesure conservee, aucun NFC ecrit.')
        await self.g['bambuddy_request']('POST', native_weight, {'spool_id': spool_id, 'weight_grams': gross})
        fresh = await self.g['_w3_get_spool'](spool_id)
        if abs(float(fresh.get('weight_used', -1000)) - wanted_used) > 1.0:
            fail(502, 'La relecture Bambuddy ne confirme pas la mesure. Aucun NFC ecrit.')
        authoritative_remaining = round(self.g['_w3_remaining_grams'](fresh))
        with self.db() as c:
            c.execute("UPDATE w3_nfc_1831_weights SET status='ready',remaining=? WHERE event_id=?", (authoritative_remaining, event))
            row = c.execute('SELECT * FROM w3_nfc_1831_weights WHERE event_id=?', (event,)).fetchone()
        return {'bridge_ack': True, 'bambuddy_synced': True, 'spool_id': spool_id, 'revision': row['revision']}


    async def weight_dirty_list(self):
        # Une bobine est NFC DIRTY lorsque la derniere pesee autoritaire est
        # deja appliquee dans Bambuddy mais n'a pas encore ete verifiee sur
        # les deux tags physiques. Aucun etat parallele n'est invente : la
        # table de revisions de poids reste l'unique source de verite.
        with self.db() as c:
            rows = c.execute(
                """
                SELECT w.*
                FROM w3_nfc_1831_weights AS w
                JOIN (
                    SELECT spool_id, MAX(revision) AS revision
                    FROM w3_nfc_1831_weights
                    WHERE status = 'ready'
                    GROUP BY spool_id
                ) AS latest
                  ON latest.spool_id = w.spool_id
                 AND latest.revision = w.revision
                WHERE w.status = 'ready'
                  AND (w.left_verified = 0 OR w.right_verified = 0)
                  AND EXISTS (
                      SELECT 1
                      FROM w3_uid_spool_cache AS ul
                      WHERE ul.uid = w.left_uid
                        AND ul.spool_id = w.spool_id
                        AND ul.side = 'left'
                        AND ul.active = 1
                  )
                  AND EXISTS (
                      SELECT 1
                      FROM w3_uid_spool_cache AS ur
                      WHERE ur.uid = w.right_uid
                        AND ur.spool_id = w.spool_id
                        AND ur.side = 'right'
                        AND ur.active = 1
                  )
                ORDER BY w.revision DESC
                """
            ).fetchall()

        inventory = {int(item['id']): item for item in await self.spools() if item.get('id') is not None}

        items = []
        for row in rows:
            spool_id = int(row['spool_id'])
            spool = inventory.get(spool_id)
            if not spool or spool.get('archived_at'):
                continue

            brand = str(spool.get('brand') or '').strip()
            material = str(spool.get('material') or '').strip()
            color_name = str(spool.get('color_name') or '').strip()
            parts = [part for part in (brand, material, color_name) if part]
            label = ' '.join(parts) if parts else f'Bobine #{spool_id}'

            items.append({
                'spool_id': spool_id,
                'revision': int(row['revision']),
                'gross_g': int(row['gross']),
                'tare_g': int(row['tare']),
                'remaining_g': int(row['remaining']),
                'left_uid': str(row['left_uid']),
                'right_uid': str(row['right_uid']),
                'left_verified': bool(row['left_verified']),
                'right_verified': bool(row['right_verified']),
                'brand': brand,
                'material': material,
                'color_name': color_name,
                'label': label,
                'archived': bool(spool.get('archived_at')),
            })

        return {
            'count': len(items),
            'items': items,
        }

    async def pair_check(self, payload):
        pair = self.pair(payload)
        spool = int(payload.get('spool_id') or 0)
        for side, uid in pair.items():
            await self.guard_job(side, uid, spool)
        return {'allowed': True, 'spool_id': spool}

    def check_tag_image(self, image_hex, spool):
        try:
            data = bytes.fromhex(image_hex)
            if len(data) != MAX_STATIC_BYTES or data[0] != 3:
                raise ValueError()
            offset = 2
            size = data[1]
            if size == 255:
                size = int.from_bytes(data[2:4], 'big')
                offset = 4
            end = offset + size
            if end >= MAX_STATIC_BYTES or data[end] != 0xfe:
                raise ValueError()
            found = False
            while offset < end:
                flags, type_length = data[offset:offset + 2]
                if flags & 0x20 or flags & 0x08:  # chunked ou ID non pris en charge
                    raise ValueError()
                pos = offset + 2
                if flags & 0x10:
                    payload_size = data[pos]; pos += 1
                else:
                    payload_size = int.from_bytes(data[pos:pos + 4], 'big'); pos += 4
                type_data = data[pos:pos + type_length]; pos += type_length
                payload = data[pos:pos + payload_size]
                offset = pos + payload_size
                if offset > end:
                    raise ValueError()
                if type_data == b'application/vnd.wylyn3d.spool+json':
                    metadata = json.loads(payload)
                    if int(metadata['bambuddy_id']) != spool:
                        fail(409, 'Le contenu physique ne correspond pas au Bridge. Reparer le tag avant sa pesee.')
                    found = True
            if not found or offset != end:
                raise ValueError()
        except (ValueError, TypeError, IndexError, KeyError, UnicodeDecodeError):
            fail(409, 'NDEF inconnu ou trop grand. Aucun bloc poids ecrit.')

    async def weight_job(self, side, uid, image_hex=None):
        uid = self.uid(uid)
        if side not in ('left', 'right'):
            fail(422, 'Cote invalide.')
        if self.g['_w3_pending_write_payload_dict']() or self.tx(uid):
            fail(409, 'Encodage actif.')
        local = self.g['resolve_uid'](uid)
        if not local:
            return {'pending': False}
        spool = int(local['spool_id'])
        if image_hex is not None:
            self.check_tag_image(image_hex, spool)
        if await self.owners(uid) != [spool]:
            fail(409, 'Association UID incoherente.')
        with self.db() as c:
            row = c.execute("SELECT * FROM w3_nfc_1831_weights WHERE spool_id=? ORDER BY revision DESC LIMIT 1", (spool,)).fetchone()
        if not row or row['status'] != 'ready' or row[f'{side}_uid'] != uid:
            return {'pending': False}
        fresh = await self.g['_w3_get_spool'](spool)
        if round(self.g['_w3_remaining_grams'](fresh)) != row['remaining'] or int(fresh['core_weight']) != row['tare']:
            fail(409, 'Poids Bambuddy modifie depuis la pesee. Repeser.')
        ndef_patch = None

        if image_hex is not None:
            try:
                ndef_patch = _weight_ndef_patch(
                    image_hex,
                    row['remaining'],
                )
            except (
                ValueError,
                TypeError,
                IndexError,
            ):
                fail(
                    409,
                    'Impossible de preparer la mise a jour NDEF du poids.',
                )

        block = weight_block(
            spool,
            row['revision'],
            row['gross'],
            row['tare'],
            row['remaining'],
        )

        start = SLOT_PAGES[
            row['revision'] % 2
        ]

        job = {
            'pending': True,
            'spool_id': spool,
            'revision': row['revision'],
            'write_start_page': start,
            'write_end_page': start + 7,
            'write_bytes': 32,
            'write_user_data_hex': block.hex(),
            'ndef_write_start_page': 0,
            'ndef_write_end_page': 0,
            'ndef_write_bytes': 0,
            'ndef_write_user_data_hex': '',
        }

        if ndef_patch is not None:
            (
                ndef_start,
                ndef_end,
                ndef_data,
            ) = ndef_patch

            job.update({
                'ndef_write_start_page': ndef_start,
                'ndef_write_end_page': ndef_end,
                'ndef_write_bytes': len(ndef_data),
                'ndef_write_user_data_hex': ndef_data.hex(),
            })

        # R2: the physical job only leaves the Bridge AFTER the persistent
        # write lease is committed; a simultaneous release cannot overtake it.
        with self.db() as c:
            c.execute('BEGIN IMMEDIATE')
            _w3_uid_guard.claim_write_lease(c, uid, 'weight_update', spool, row['revision'])
        return job

    async def weight_result(self, payload):
        side, uid = payload.get('side'), self.uid(payload.get('uid'))
        job = await self.weight_job(side, uid)
        if not job.get('pending') or job['revision'] != payload.get('revision') or payload.get('success') is not True:
            fail(409, 'Resultat poids perime ou non verifie.')
        with self.db() as c:
            c.execute('BEGIN IMMEDIATE')
            _w3_uid_guard.assert_not_releasing(c, uid)
            c.execute(f'UPDATE w3_nfc_1831_weights SET {side}_verified=1 WHERE revision=?', (job['revision'],))
            row = c.execute(
                'SELECT left_verified,right_verified,left_uid,right_uid FROM w3_nfc_1831_weights WHERE revision=?', (job['revision'],),
            ).fetchone()
            complete = bool(row and row['left_verified'] and row['right_verified'])
            if complete:
                for tag in (row['left_uid'], row['right_uid']):
                    _w3_uid_guard.finish_write_lease(c, tag, 'weight_update', job['spool_id'], job['revision'])
        return {'ack': True, 'revision': job['revision'], 'complete': complete}


def install(app, namespace):
    service = Service(namespace)
    @app.get('/api/station/nfc/capabilities')
    async def capabilities():
        spec = await service.api()
        return {'protocol_version': 1831, 'version': VERSION, 'uid_prevalidation': True,
                'native_weight_supported': 'post' in spec['paths'].get('/api/v1/spoolbuddy/scale/update-spool-weight', {}),
                'weight_slot_pages': SLOT_PAGES, 'static_max_bytes': MAX_STATIC_BYTES}
    @app.get('/api/station/nfc/session-status/{spool_id}')
    async def session_status(spool_id: int):
        session = service.g['_w3_dual_session'](spool_id)
        pending_payload = service.g['_w3_pending_write_payload_dict']()
        pending = bool(pending_payload and int(pending_payload['spool_id']) == spool_id)
        with service.db() as c:
            committed = c.execute("SELECT COUNT(*) FROM w3_nfc_1831_tx WHERE spool_id=? AND uid IN (?,?) AND state='committed' AND verified=1", (spool_id, session['left_uid'], session['right_uid'])).fetchone()[0]
        complete = bool(session['completed']) and committed == 2
        left, right = bool(session['left_verified']), bool(session['right_verified'])
        phase = 'complete' if complete else 'finalizing' if left and right else 'waiting_right' if left else 'waiting_left' if pending else 'queued'
        return {'spool_id': spool_id, 'pending': pending, 'left_verified': left,
                'right_verified': right, 'completed': complete, 'phase': phase}
    @app.post('/api/station/nfc/finalize')
    async def finalize(payload: dict):
        spool = int(payload.get('spool_id') or 0)
        async with service.lock:
            session = service.g['_w3_dual_session'](spool)
            if not session['left_verified'] or not session['right_verified']:
                fail(409, 'Deux tags verifies requis.')
            tx = service.tx(session['right_uid'])
            if not tx or not tx['verified']:
                fail(409, 'Preuve de job absente.')
            if not service.g['_w3_pending_write_payload_dict']():
                await service.complete(spool)
                with service.db() as c:
                    c.execute('UPDATE dual_tag_write_sessions SET completed=1 WHERE spool_id=?', (spool,))
                return {'status': 'complete', 'spool_id': spool}
            proof = service.g['W3DualNfcWriteResultInput'](
                side='right', uid=tx['uid'], spool_id=spool, success=True, job_token=tx['token'])
            return await service.g['w3_dual_write_result'](proof)
    @app.get('/api/station/recovery/status')
    async def recovery_status():
        return service.recovery_status

    @app.post('/api/station/recovery/run')
    async def recovery_run():
        async with service.lock:
            return await service.recovery_audit()

    @app.post('/api/station/nfc/finalize-recycled/{spool_id}')
    async def finalize_recycled(spool_id: int):
        async with service.lock:
            return await service.finalize_recycled_owners(spool_id)

    @app.post('/api/station/nfc/recycle-plan')
    async def recycle_plan(payload: dict):
        async with service.lock:
            return await service.plan(payload)
    @app.post('/api/station/nfc/recycle-confirm')
    async def recycle_confirm(payload: dict):
        async with service.lock:
            return await service.confirm(payload)

    @app.post('/api/spool/recycle-create')
    async def recycle_create(payload: dict):
        async with service.lock:
            return await service.recycle_create(payload)

    @app.post('/api/station/nfc/weight')
    async def measure(payload: dict):
        async with service.lock:
            return await service.measure(payload)
    @app.get('/api/station/nfc/weight-dirty')
    async def weight_dirty():
        async with service.lock:
            return await service.weight_dirty_list()

    @app.post('/api/station/nfc/pair-check')
    async def pair_check(payload: dict):
        async with service.lock:
            return await service.pair_check(payload)
    @app.post('/api/station/nfc/weight-job')
    async def weight_job(payload: dict):
        async with service.lock:
            return await service.weight_job(payload.get('side'), payload.get('uid'), payload.get('tag_user_data_hex', ''))
    @app.post('/api/station/nfc/weight-result')
    async def weight_result(payload: dict):
        async with service.lock:
            return await service.weight_result(payload)
    # V1.8.94N: one station HTTPS round-trip prepares BOTH authoritative
    # revisions. The existing tag-image, ownership and Bambuddy checks apply
    # independently on each side; never authorize one valid + one invalid tag.
    @app.post('/api/station/nfc/weight-jobs-batch')
    async def weight_jobs_batch(payload: dict):
        left, right = payload.get('left'), payload.get('right')
        if not isinstance(left, dict) or not isinstance(right, dict):
            fail(422, 'Les deux descriptions NFC sont obligatoires.')
        async with service.lock:
            lp = await service.weight_job('left', left.get('uid'), left.get('tag_user_data_hex', ''))
            rp = await service.weight_job('right', right.get('uid'), right.get('tag_user_data_hex', ''))
            if (not lp.get('pending') or not rp.get('pending') or
                lp['spool_id'] != rp['spool_id'] or lp['revision'] != rp['revision']):
                fail(409, 'Deux jobs de meme bobine et de meme revision requis.')
            return {'left': lp, 'right': rp, 'spool_id': lp['spool_id'],
                    'revision': lp['revision'], 'batch': True}

    # V1.8.94N: background ACK. The S3 persists this request ONLY after BOTH
    # readers independently wrote/read-back their correct authorized bytes.
    # The Bridge re-checks latest Bambuddy weight, UID owners and revision,
    # then updates both verified flags in ONE sqlite transaction.
    @app.post('/api/station/nfc/weight-results-batch')
    async def weight_results_batch(payload: dict):
        left, right = payload.get('left'), payload.get('right')
        if not isinstance(left, dict) or not isinstance(right, dict):
            fail(422, 'Deux resultats NFC requis.')
        if left.get('success') is not True or right.get('success') is not True:
            fail(409, 'Aucun acquittement sans deux relectures physiques reussies.')
        if left.get('side') != 'left' or right.get('side') != 'right':
            fail(422, 'Cotes NFC invalides.')
        try:
            rev_l, rev_r = int(left['revision']), int(right['revision'])
        except (KeyError, ValueError, TypeError):
            fail(422, 'Revisions NFC invalides.')
        if rev_l < 1 or rev_l != rev_r:
            fail(409, 'Revisions des tags differentes.')
        async with service.lock:
            # Existing weight_job checks owners, latest revision, Bambuddy
            # content and pending encoding. No stale offline ACK is accepted.
            lj = await service.weight_job('left', left.get('uid'))
            rj = await service.weight_job('right', right.get('uid'))
            if (not lj.get('pending') or not rj.get('pending') or
                lj.get('revision') != rev_l or rj.get('revision') != rev_l or
                lj.get('spool_id') != rj.get('spool_id')):
                fail(409, 'Acquittement ancien ou bobines incompatibles.')
            spool_id = int(lj['spool_id'])
            with service.db() as c:
                c.execute('BEGIN IMMEDIATE')
                for tag in (service.uid(left.get('uid')), service.uid(right.get('uid'))):
                    _w3_uid_guard.assert_not_releasing(c, tag)
                updated = c.execute(
                    "UPDATE w3_nfc_1831_weights SET left_verified=1,right_verified=1 "
                    "WHERE revision=? AND spool_id=? AND status='ready' AND left_uid=? AND right_uid=?",
                    (rev_l, spool_id, service.uid(left.get('uid')), service.uid(right.get('uid'))),
                )
                if updated.rowcount != 1:
                    fail(409, 'Transaction NFC non retrouvee.')
                for tag in (service.uid(left.get('uid')), service.uid(right.get('uid'))):
                    _w3_uid_guard.finish_write_lease(c, tag, 'weight_update', spool_id, rev_l)
            return {'ack': True, 'complete': True, 'revision': rev_l, 'spool_id': spool_id}
    # W3_P10_COMMIT_PLAN_BEGIN
    from w3_weight_p10 import install as _w3_p10_install
    _w3_p10_install(app, service)
    # W3_P10_COMMIT_PLAN_END
    return service
