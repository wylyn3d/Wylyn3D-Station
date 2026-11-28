"""Wylyn3D Station — Destination inventory API, review candidate.

Do not confuse Bambuddy *inventory* assignments with a physical filament load.
Idempotent for completed transitions. Partial failures reported, never as success.
The site's existing Web session+CSRF and Station Bearer scope protect /api business.
"""
from __future__ import annotations

import asyncio
from typing import Any, Awaitable, Callable
from fastapi import FastAPI, HTTPException
from pydantic import BaseModel, Field


class DestinationInput(BaseModel):
    spool_id: int = Field(gt=0)
    destination: str
    printer_id: int | None = Field(default=None, gt=0)
    ams_id: int | None = Field(default=None, ge=0)
    tray_id: int | None = Field(default=None, ge=0)
    storage_location: str | None = Field(default=None, max_length=120)


def _objects(payload: Any, *keys: str) -> list[dict]:
    if isinstance(payload, list):
        return [item for item in payload if isinstance(item, dict)]
    if isinstance(payload, dict):
        for key in keys:
            if isinstance(payload.get(key), list):
                return _objects(payload[key])
    return []


def _num(item: Any) -> int | None:
    try:
        if isinstance(item, bool): return None
        return int(item)
    except (ValueError, TypeError):
        return None


def install_destinations(app: FastAPI, bambuddy_get: Callable[..., Awaitable[Any]],
                         bambuddy_request: Callable[..., Awaitable[Any]]) -> None:
    lock = asyncio.Lock()

    async def assignments() -> list[dict]:
        try:
            return _objects(await bambuddy_get(['/api/v1/inventory/assignments']), 'items', 'assignments', 'data')
        except Exception as exc:
            raise HTTPException(502, 'Lecture des affectations AMS impossible') from exc

    async def read_spool(spool_id: int) -> dict:
        try:
            record = await bambuddy_get([f'/api/v1/inventory/spools/{spool_id}'])
        except Exception as exc:
            raise HTTPException(502, 'Fiche bobine Bambuddy indisponible') from exc
        if not isinstance(record, dict) or _num(record.get('id')) != spool_id:
            raise HTTPException(404, 'Bobine introuvable dans Bambuddy')
        return record

    async def printer_status(printer_id: int) -> dict:
        try:
            data = await bambuddy_get([f'/api/v1/printers/{printer_id}/status'])
        except Exception as exc:
            raise HTTPException(502, 'Etat de l imprimante indisponible') from exc
        if not isinstance(data, dict) or _num(data.get('id')) != printer_id:
            raise HTTPException(502, 'Etat imprimante non exploitable')
        return data

    def physical_slots(status: dict, assigned: list[dict], printer_id: int) -> list[dict]:
        found=[]
        for ams in _objects(status.get('ams')):
            ams_id=_num(ams.get('id'))
            if ams_id is None: continue
            for tray in _objects(ams.get('tray')):
                tray_id=_num(tray.get('id'))
                # Un slot vide (`exists=false`) reste selectionnable : c'est souvent
                # precisement celui ou l'utilisateur va installer sa bobine.
                if tray_id is None: continue
                owner=next((row for row in assigned
                            if _num(row.get('printer_id'))==printer_id
                            and _num(row.get('ams_id'))==ams_id
                            and _num(row.get('tray_id'))==tray_id),None)
                found.append({'ams_id':ams_id,'tray_id':tray_id,
                              'label':f'AMS {ams_id + 1} — slot {tray_id + 1}',
                              'assigned_spool_id': _num(owner.get('spool_id')) if owner else None,
                              'filament_detected': tray.get('exists') is True})
        return found

    async def read_printers() -> list[dict]:
        try:
            raw=await bambuddy_get(['/api/v1/printers/'])
        except Exception as exc:
            raise HTTPException(502, 'Inventaire imprimantes indisponible') from exc
        items=[]
        for p in _objects(raw,'printers','items','data'):
            pid=_num(p.get('id'))
            if pid and pid > 0:
                items.append({'id':pid,'name':str(p.get('name') or f'Imprimante #{pid}')[:100]})
        return items

    @app.get('/api/spool/destinations/options')
    async def destination_options(printer_id: int | None = None, spool_id: int | None = None) -> dict:
        if printer_id is not None and printer_id <= 0: raise HTTPException(422,'printer_id invalide')
        if spool_id is not None and spool_id <= 0: raise HTTPException(422,'spool_id invalide')
        printers=await read_printers()
        assigned=await assignments()
        slots=[]
        if printer_id is not None:
            if not any(p['id']==printer_id for p in printers): raise HTTPException(404,'Imprimante inconnue')
            slots=physical_slots(await printer_status(printer_id),assigned,printer_id)
        mine=[]
        if spool_id is not None:
            mine=[{'printer_id':_num(row.get('printer_id')),'ams_id':_num(row.get('ams_id')),
                   'tray_id':_num(row.get('tray_id'))}
                  for row in assigned if _num(row.get('spool_id'))==spool_id]
        return {'printers':printers,'slots':slots,'current_assignments':mine,
                'mode':'inventory_only','warning':'Ne charge pas physiquement le filament'}

    @app.post('/api/spool/destinations/apply')
    async def destination_apply(p: DestinationInput) -> dict:
        if p.destination not in ('stock','external','ams'):
            raise HTTPException(422,'Destination inconnue')
        if p.destination=='ams' and any(v is None for v in (p.printer_id,p.ams_id,p.tray_id)):
            raise HTTPException(422,'Imprimante, AMS et slot obligatoires')
        if p.storage_location and any(ord(c)<32 for c in p.storage_location):
            raise HTTPException(422,'Nom d emplacement invalide')
        # Serialise requests in this Bridge process; the final remote read verifies
        # success but cross-process Bambuddy changes remain possible.
        async with lock:
            spool=await read_spool(p.spool_id)
            before=await assignments()
            mine=[row for row in before if _num(row.get('spool_id'))==p.spool_id]
            goal=(p.printer_id,p.ams_id,p.tray_id)
            label=(p.storage_location or '').strip() or ('Stock' if p.destination=='stock' else 'Porte-bobine extérieur')
            if p.destination=='ams':
                assert p.printer_id is not None and p.ams_id is not None and p.tray_id is not None
                printers=await read_printers()
                if not any(x['id']==p.printer_id for x in printers):
                    raise HTTPException(404,'Imprimante absente')
                slots=physical_slots(await printer_status(p.printer_id),before,p.printer_id)
                if not any((s['ams_id'],s['tray_id'])==(p.ams_id,p.tray_id) for s in slots):
                    raise HTTPException(409,'Slot non present dans le statut reel de cette imprimante')
                occupant=next((x for x in before if (_num(x.get('printer_id')),_num(x.get('ams_id')),_num(x.get('tray_id')))==goal and _num(x.get('spool_id'))!=p.spool_id),None)
                if occupant: raise HTTPException(409,'Slot deja affecte a une autre bobine : aucune substitution automatique')
                chosen=next((x for x in slots if (x['ams_id'],x['tray_id'])==(p.ams_id,p.tray_id)),None)
                if chosen and chosen.get('filament_detected') and not any((_num(x.get('printer_id')),_num(x.get('ams_id')),_num(x.get('tray_id')))==goal for x in mine):
                    raise HTTPException(409,'Filament physiquement present dans ce slot : retirer ou verifier dans Bambuddy avant affectation')
                label=f'AMS {p.ams_id+1} / slot {p.tray_id+1}'
            else:
                goal=None
            # Remove old slots first to avoid two slots simultaneously referring
            # to the same spool. An interrupted sequence is explicit, retryable.
            try:
                for row in mine:
                    prev=(_num(row.get('printer_id')),_num(row.get('ams_id')),_num(row.get('tray_id')))
                    if None in prev: raise RuntimeError('Affectation ancienne mal formee')
                    if prev != goal:
                        await bambuddy_request('DELETE',f'/api/v1/inventory/assignments/{prev[0]}/{prev[1]}/{prev[2]}')
                if goal is not None and not any((_num(row.get('printer_id')),_num(row.get('ams_id')),_num(row.get('tray_id')))==goal for row in mine):
                    await bambuddy_request('POST','/api/v1/inventory/assignments',{'spool_id':p.spool_id,'printer_id':p.printer_id,'ams_id':p.ams_id,'tray_id':p.tray_id})
                if (spool.get('storage_location') or '') != label:
                    await bambuddy_request('PATCH',f'/api/v1/inventory/spools/{p.spool_id}',{'storage_location':label})
                # Verify on Bambuddy, not a local optimistic result.
                checked=await assignments()
                checked_mine=[(_num(row.get('printer_id')),_num(row.get('ams_id')),_num(row.get('tray_id')))
                              for row in checked if _num(row.get('spool_id'))==p.spool_id]
                checked_spool=await read_spool(p.spool_id)
                if (checked_mine != ([] if goal is None else [goal])
                     or checked_spool.get('storage_location')!=label):
                    raise RuntimeError('Incoherence de verification apres mise a jour')
            except HTTPException: raise
            except Exception as exc:
                # Partial states remain visible: never claim success. Retry is
                # idempotent, and an operator can inspect inventory if needed.
                raise HTTPException(502,'Affectation non confirmee : verifier Bambuddy puis reessayer; operation partielle possible') from exc
            return {'status':'verified','spool_id':p.spool_id,'destination':p.destination,
                    'storage_location':label,'assignment':({'printer_id':p.printer_id,'ams_id':p.ams_id,'tray_id':p.tray_id} if goal is not None else None),
                    'physical_load_performed':False}
