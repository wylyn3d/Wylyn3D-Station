/* R16: LAB-ONLY browser admission for R15 durable quick-create.
   No retried POST after an ambiguous result, including across page reloads.
   This is a UI safety aid, NOT a substitute for server-side R15 ledger.
*/
(() => {
  'use strict';
  const STORAGE_KEY = 'w3:p28j:r16:unresolved-create:v1';
  const LOCK_NAME = 'w3:p28j:r16:quick-create';
  const KEY_RE = /^[a-f0-9]{32}$/;

  class PendingCreateError extends Error {
    constructor(message) {
      super(message);
      this.name = 'R16PendingCreateError';
    }
  }

  function storage() {
    if (!window.localStorage) throw new Error('R16 : stockage local indisponible ; création interdite.');
    return window.localStorage;
  }

  function pending() {
    const raw = storage().getItem(STORAGE_KEY);
    if (raw === null) return null;
    let obj;
    try { obj = JSON.parse(raw); }
    catch (_) { throw new PendingCreateError('R16 : journal local illisible ; contrôle manuel requis.'); }
    if (!obj || obj.version !== 1 || !KEY_RE.test(obj.key) ||
        !['sending', 'uncertain', 'confirmed'].includes(obj.state)) {
      throw new PendingCreateError('R16 : journal local incohérent ; contrôle manuel requis.');
    }
    if (obj.state === 'confirmed' && (!Number.isSafeInteger(obj.spool_id) || obj.spool_id < 1)) {
      throw new PendingCreateError('R16 : confirmation locale corrompue ; contrôle requis.');
    }
    return obj;
  }

  function blockedMessage() {
    return 'R16 : une création précédente est peut-être enregistrée. '
      + 'Aucun nouvel envoi autorisé avant une réconciliation manuelle de l’inventaire Bambuddy.';
  }

  function randomKey() {
    if (!window.crypto?.getRandomValues || !window.isSecureContext) {
      throw new Error('R16 : origine HTTPS et générateur sécurisé obligatoires.');
    }
    const bytes = new Uint8Array(16);
    window.crypto.getRandomValues(bytes);
    return Array.from(bytes, x => x.toString(16).padStart(2, '0')).join('');
  }

  async function capability() {
    let response;
    try {
      response = await fetch('/api/w3/r15/create-capabilities', {
        method: 'GET', credentials: 'same-origin', cache: 'no-store',
      });
    } catch (_) {
      throw new Error('R16 : impossible de confirmer le mode du Bridge, création suspendue.');
    }
    // Compatibility only with pre-R15 Bridge; never silently accept 401/5xx.
    if (response.status === 404) return false;
    if (!response.ok) throw new Error(`R16 : vérification Bridge refusée (HTTP ${response.status}).`);
    let data;
    try { data = await response.json(); }
    catch (_) { throw new Error('R16 : réponse de capacités invalide.'); }
    if (data?.version !== 1 || typeof data.enabled !== 'boolean') {
      throw new Error('R16 : protocole de capacités inconnu ; création suspendue.');
    }
    if (data.enabled && (data.requires_key !== true || data.untagged_unweighed_only !== true)) {
      throw new Error('R16 : capacités de sécurité incompatibles.');
    }
    return data.enabled;
  }

  async function guardedCreate(body, postOnce) {
    if (!window.navigator?.locks?.request) {
      throw new Error('R16 : Web Locks indisponible, création protégée suspendue.');
    }
    if (typeof postOnce !== 'function') throw new TypeError('R16: missing sender');
    return window.navigator.locks.request(LOCK_NAME, async () => {
      const previous = pending();
      if (previous) {
        if (previous.state === 'confirmed') {
          throw new PendingCreateError('R16 : bobine déjà créée. Cliquer explicitement sur « Nouvelle création » avant une autre fiche.');
        }
        throw new PendingCreateError(blockedMessage());
      }
      if (body?.use_station_weight !== false || body?.gross_weight_g != null ||
          body?.associate_detected_tags !== false || body?.queue_nfc_write !== false ||
          body?.tag_type !== 'NTAG215') {
        throw new Error('R16 : seul le mode sans pesée ni NFC est autorisé.');
      }
      const key = randomKey();
      // This durable record MUST be written before the HTTP POST.
      storage().setItem(STORAGE_KEY, JSON.stringify({version: 1, key, state: 'sending'}));
      try {
        const result = await postOnce(key);
        if (!Number.isSafeInteger(Number(result?.spool_id)) || Number(result.spool_id) < 1 ||
            !['created', 'confirmed', 'already_confirmed'].includes(String(result.status))) {
          throw new Error('R16 : création distante non confirmée de manière sûre.');
        }
        // Keep a confirmed tombstone. Other tabs cannot silently create a
        // second spool after this one finishes and releases the Web Lock.
        storage().setItem(STORAGE_KEY, JSON.stringify({
          version: 1, key, state: 'confirmed', spool_id: Number(result.spool_id),
        }));
        return result;
      } catch (error) {
        try { storage().setItem(STORAGE_KEY, JSON.stringify({version: 1, key, state: 'uncertain'})); }
        catch (_) { /* sending marker is already in durable local storage */ }
        throw new PendingCreateError(`${blockedMessage()} Cause : ${error?.message || 'réponse incertaine'}`);
      }
    });
  }

  async function newCreation() {
    if (!window.navigator?.locks?.request) throw new Error('R16 : Web Locks requis.');
    return window.navigator.locks.request(LOCK_NAME, async () => {
      const old = pending();
      if (!old || old.state !== 'confirmed') {
        throw new PendingCreateError('R16 : seule une création confirmée peut être clôturée par cette action.');
      }
      storage().removeItem(STORAGE_KEY);
    });
  }

  function status() {
    const record = pending();
    return record ? (record.state === 'confirmed' ? 'confirmed' : 'blocked') : 'ready';
  }
  // Only confirmed actions may be acknowledged. Ambiguous actions cannot be cleared here.
  window.W3R16Guard = Object.freeze({capability, guardedCreate, newCreation, status, PendingCreateError});
})();
