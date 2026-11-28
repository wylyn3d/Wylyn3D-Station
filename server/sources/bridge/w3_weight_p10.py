"""P10: optional single-request authoritative Bambuddy commit plus dual NFC plan.
Only wraps existing Service.measure / Service.weight_job. Does not weaken
UID ownership, physical NFC proofs, stale revision, NVS or refill guards.
"""
from fastapi import HTTPException


def install(app, service):
    @app.post('/api/station/nfc/weight-commit-plan')
    async def weight_commit_plan(payload: dict):
        if not isinstance(payload, dict):
            raise HTTPException(422, 'JSON objet requis')
        # Never create a successful weigh result from a different/single UID.
        pair = service.pair(payload)
        if not payload.get('left_tag_image_hex') or not payload.get('right_tag_image_hex'):
            raise HTTPException(422, 'Images NFC des deux tags requises')
        async with service.lock:
            result = await service.measure(payload)
            if not isinstance(result, dict) or result.get('bridge_ack') is not True or result.get('bambuddy_synced') is not True:
                raise HTTPException(502, 'Bambuddy non confirme : tags interdits')
            spool_id, revision = int(result.get('spool_id') or 0), int(result.get('revision') or 0)
            if spool_id <= 0 or revision <= 0:
                raise HTTPException(502, 'Revision de poids invalide : tags interdits')
            # Reuses all the production Bridge checks, including current
            # Bambuddy weight/core and image-specific NDEF validation.
            left = await service.weight_job('left', pair['left'], payload['left_tag_image_hex'])
            right = await service.weight_job('right', pair['right'], payload['right_tag_image_hex'])
            def valid(job, side):
                return (isinstance(job, dict) and job.get('pending') is True
                        and int(job.get('spool_id') or 0) == spool_id
                        and int(job.get('revision') or 0) == revision
                        and int(job.get('write_bytes') or 0) == 32
                        and int(job.get('write_start_page') or 0) in (112, 120)
                        and isinstance(job.get('write_user_data_hex'), str)
                        and len(job['write_user_data_hex']) == 64)
            if not valid(left, 'left') or not valid(right, 'right'):
                raise HTTPException(409, 'Jobs NFC incoherents : tags interdits')
            return {**result, 'left': left, 'right': right}
