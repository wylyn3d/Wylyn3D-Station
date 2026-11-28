/* Wylyn3D Bambuddy : consultation uniquement ; jamais d'ecriture implicite. */
(() => {
  'use strict';
  const $ = (id) => document.getElementById(id);
  // W3_P22_WEB_STATES_20261025 : status merged by Bridge, no Station token in browser.
  const endpoint = '/api/web/spools/inventory';
  let spools = [];
  let loaded = false;
  let refreshing = false;
  const number = (value) => Number(value || 0).toLocaleString('fr-FR', {maximumFractionDigits:1});
  const safe = (value) => String(value ?? '').replace(/[&<>"']/g, (ch) => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[ch]));
  function itemsFrom(value) {
    if (Array.isArray(value)) return value;
    for (const k of ['spools','items','results']) if (Array.isArray(value?.[k])) return value[k];
    return [];
  }
  function toSpool(row) {
    const id = Number(row.spool_id ?? row.id ?? 0);
    const nominal = Number(row.label_weight || 0);
    const workflow = ['prepared','weighed','encoded','nfc_missing'].includes(row.workflow_state)
      ? row.workflow_state : null;
    // "prepared" overrides any nominal placeholder in Bambuddy. Unknown != 0.
    const remaining = workflow === 'prepared' ? null : row.remaining_g != null ? Number(row.remaining_g)
      : workflow ? null : nominal ? Math.max(0, nominal - Number(row.weight_used || 0)) : null;
    return {
      id, workflow, nominal: Number(row.nominal_g ?? row.label_weight ?? 0),
      remaining: Number.isFinite(remaining) ? remaining : null,
      active: row.active !== false && !row.archived,
      tagged: Boolean(row.has_tags || (Array.isArray(row.tags) && row.tags.length >= 2)),
      label: [row.brand, row.material, row.subtype, row.color_name].filter(Boolean).join(' · ') || row.label || `Bobine #${id}`,
    };
  }
  function filtered() {
    const search = ($('w3BamSearch')?.value || '').toLocaleLowerCase('fr-FR').trim();
    const mode = $('w3BamFilter')?.value || 'all';
    return spools.filter((s) => s.active && (!search || (`${s.id} ${s.label}`).toLocaleLowerCase('fr-FR').includes(search)) &&
      (mode === 'low' ? s.remaining !== null && s.remaining < 200 : mode === 'untagged' ? !s.tagged : mode === 'prepared' ? s.workflow === 'prepared' : mode === 'weighed' ? s.workflow === 'weighed' : mode === 'encoded' ? s.workflow === 'encoded' : true));
  }
  function renderStats() {
    const active = spools.filter((s) => s.active);
    const known = active.filter((s) => s.remaining !== null);
    const pending = active.filter((s) => s.workflow === 'prepared');
    if ($('w3BamPending')) $('w3BamPending').textContent = String(pending.length);
    $('w3BamCount').textContent = String(active.length);
    $('w3BamWeight').textContent = `${number(known.reduce((sum, s) => sum + s.remaining, 0) / 1000)} kg`;
    $('w3BamLow').textContent = String(known.filter((s) => s.remaining < 200).length);
    $('w3BamNoTags').textContent = String(active.filter((s) => !s.tagged).length);
  }
  function render() {
    if (!loaded) return;
    const active = spools.filter((s) => s.active);
    const list = filtered().sort((a,b) => b.id - a.id);
    const statusText = (s) => s.workflow === 'prepared' ? 'À peser'
      : s.workflow === 'weighed' ? 'Pesée validée · NFC à encoder'
      : s.workflow === 'encoded' ? 'NFC encodé'
      : s.workflow === 'nfc_missing' ? 'Tags absents · vérification nécessaire'
      : 'Suivi historique';
    const statusStyle = (s) => s.workflow === 'prepared' ? 'is-prepared'
      : s.workflow === 'weighed' ? 'is-weighed'
      : s.workflow === 'encoded' ? 'is-encoded' : '';
    $('w3BamList').innerHTML = list.length ? list.slice(0, 200).map((s) => `<div class="w3-bam-item">
      <div><strong>#${s.id} — ${safe(s.label)}</strong>
      <small>${s.tagged ? 'Tags NFC enregistrés' : 'Sans paire NFC enregistrée'}</small>
      <span class="w3-p22-status ${statusStyle(s)}">${statusText(s)}</span>
      <button class="w3-p23b-destination" type="button" data-w3-p23b-id="${s.id}">Destination…</button></div>
      <strong>${s.remaining === null
        ? s.workflow === 'prepared' ? 'À mesurer' : '—'
        : number(s.remaining) + ' g'}
      ${s.workflow === 'prepared' && s.nominal > 0
        ? `<small class="w3-p22-nominal">Nominal ${number(s.nominal)} g</small>` : ''}</strong>
    </div>`).join('') : '<p class="hint">Aucune bobine correspondant aux filtres.</p>';
    const missing = active.filter(s => s.workflow === 'prepared').length;
    $('w3BamStatus').textContent = `${list.length} résultat(s) sur ${active.length} bobine(s) actives · ${missing} en attente de pesée · ${list.length > 200 ? '200 premiers affichés' : 'inventaire Bambuddy / registre P21D'}`;
  }
  async function refresh() {
    if (refreshing) return;
    refreshing = true;
    $('w3BamStatus').textContent = 'Récupération du stock Bambuddy…';
    try {
      const response = await fetch(endpoint, {cache:'no-store'});
      if (!response.ok) throw Error(`Bridge HTTP ${response.status}`);
      spools = itemsFrom(await response.json()).map(toSpool).filter((s) => Number.isInteger(s.id) && s.id > 0);
      loaded = true;
      renderStats();
      render();
    } catch (error) {
      $('w3BamStatus').textContent = `Stock indisponible : ${error.message}`;
      $('w3BamList').textContent = '';
    } finally {
      refreshing = false;
    }
  }
  function openBambuddy() {
    // Chaque navigateur peut avoir une URL de Bambuddy differente (LAN / Tailscale).
    let url = '';
    try { url = localStorage.getItem('wylyn3d.bambuddyUrl') || ''; } catch (_) {}
    if (!url) {
      url = window.prompt('Adresse de Bambuddy accessible depuis cet appareil (http:// ou https://) :', '') || '';
    }
    if (!url) return;
    try {
      const address = new URL(url);
      if (!['http:', 'https:'].includes(address.protocol) || !address.hostname || address.username || address.password) {
        throw Error('URL refusée');
      }
      try { localStorage.setItem('wylyn3d.bambuddyUrl', address.href); } catch (_) {}
      window.open(address.href, '_blank', 'noopener,noreferrer');
    } catch (_) {
      window.alert('Indique une URL Bambuddy valide commençant par http:// ou https://.');
    }
  }

  // W3_P23B_WEB_DESTINATIONS_20261025 — no implicit NFC or scale activity.
  let locationBusy = false;
  let destinationSpool = null;
  let slots = [];
  const idOk = (n) => Number.isSafeInteger(Number(n)) && Number(n)>0;

  async function readJson(url, options={}) {
    const response=await fetch(url,{credentials:'same-origin',cache:'no-store',...options});
    let value={}; try {value=await response.json();} catch (_) {}
    if (!response.ok) throw Error(typeof value.detail==='string' ? value.detail : `HTTP ${response.status}`);
    return value;
  }
  async function csrfHeader() {
    const auth=await readJson('/api/auth/web/status');
    return auth.csrf ? {'X-W3-CSRF':auth.csrf} : {};
  }
  function modal() {
    let node=$('w3P23BDestinationDialog');
    if (node) return node;
    node=document.createElement('dialog');node.id='w3P23BDestinationDialog';node.className='w3-p23b-dialog';
    node.innerHTML=`<form method="dialog" class="w3-p23b-form">
      <h3 id="w3P23BTitle">Destination</h3>
      <p id="w3P23BHint" class="hint"></p>
      <label><input type="radio" name="w3P23BMode" value="stock" checked> Stock</label>
      <label><input type="radio" name="w3P23BMode" value="external"> Support externe</label>
      <label><input type="radio" name="w3P23BMode" value="ams"> AMS + emplacement</label>
      <label id="w3P23BLabelWrap" hidden>Emplacement du support externe
        <input id="w3P23BLabel" type="text" maxlength="100" value="Porte-bobine extérieur"></label>
      <label id="w3P23BSlotWrap" hidden>Emplacement AMS
        <select id="w3P23BSlot"></select></label>
      <p id="w3P23BMessage" role="status" aria-live="polite"></p>
      <div class="w3-p23b-actions"><button type="button" id="w3P23BSave">Confirmer la destination</button>
        <button type="button" id="w3P23BCancel" class="secondary">Plus tard</button></div>
    </form>`;
    document.body.appendChild(node);
    const update=()=>{
      const m=node.querySelector('input[name="w3P23BMode"]:checked')?.value;
      $('w3P23BLabelWrap').hidden=m!=='external';
      $('w3P23BSlotWrap').hidden=m!=='ams';
      const idx=$('w3P23BSlot').value; const selected = idx !== '' ? slots[Number(idx)] : null;
      $('w3P23BSave').disabled=locationBusy || (m==='ams' && (!selected?.free || destinationSpool?.workflow === 'prepared' || destinationSpool?.workflow === 'weighed'));
    };
    node.querySelectorAll('[name="w3P23BMode"]').forEach(el=>el.addEventListener('change',update));
    $('w3P23BSlot').addEventListener('change',update);
    $('w3P23BCancel').addEventListener('click',()=>{if(!locationBusy) node.close();});
    $('w3P23BSave').addEventListener('click',saveDestination);
    node.addEventListener('close',()=>{destinationSpool=null;slots=[];});
    return node;
  }
  function note(s){$('w3P23BMessage').textContent=s;}
  async function loadSlots(spool) {
    const amsInput=modal().querySelector('input[value="ams"]');
    amsInput.disabled=true;
    if (spool.workflow==='prepared' || spool.workflow==='weighed') {
      amsInput.title='Terminer la pesée et les deux tags NFC avant affectation AMS';return;
    }
    if (!spool.tagged) {amsInput.title='Paire NFC requise avant affectation AMS';return;}
    if (typeof window.w3BridgePrinterId !== 'function' ||
        typeof window.w3SelectedPrinterId !== 'function' ||
        Number(window.w3BridgePrinterId()) !== Number(window.w3SelectedPrinterId())) {
      amsInput.title='Vérifier la sélection imprimante dans Réglages';return;
    }
    try {
      const data=await readJson('/api/web/printer/ams-destination-slots?printer_id='+encodeURIComponent(window.w3SelectedPrinterId()));
      if (destinationSpool?.id!==spool.id) return;
      const rows = Array.isArray(data.slots) ? data.slots : [];
      slots = rows.map(x=>({
        ams_id: Number(x.ams_id),tray_id:Number(x.tray_id),
        status:String(x.status||'unknown'),
        free:data.connected===true && x.status==='free' && x.selectable===true,
        label:`AMS ${Number(x.ams_id)+1} · emplacement ${Number(x.tray_id)+1}`
      })).filter(x=>Number.isInteger(x.ams_id)&&x.ams_id>=0&&x.ams_id<=15&&
                   Number.isInteger(x.tray_id)&&x.tray_id>=0&&x.tray_id<=3);
      const select=$('w3P23BSlot');select.replaceChildren();
      const placeholder=document.createElement('option');placeholder.value='';placeholder.textContent='Choisir un emplacement libre…';
      placeholder.selected=true;placeholder.disabled=true;select.append(placeholder);
      slots.forEach((x,i)=>{
        const opt=document.createElement('option');opt.value=String(i);
        opt.disabled=!x.free;
        opt.textContent=x.label+(x.free?' — Libre': x.status==='occupied'?' — Occupé':' — État inconnu');
        select.append(opt);
      });
      const count=slots.filter(x=>x.free).length;
      amsInput.disabled=count===0;
      amsInput.title=count?'':'Aucun emplacement physiquement libre confirmé';
      note(count?`${count} slot(s) libre(s) confirmés. Les slots occupés sont grisés.`:
        'Aucun emplacement AMS libre confirmé. Vérifie les bobines présentes et la connexion de la P1S.');
      amsInput.dispatchEvent(new Event('change',{bubbles:true}));
    }catch(error){note('AMS indisponible : '+error.message);}
  }
  async function openDestination(id, afterCreate=false) {
    if(locationBusy || !idOk(id)) return;
    try {
      // Fresh inventory, never assign using a stale cached state.
      const data=await readJson(endpoint);
      const spool=itemsFrom(data).map(toSpool).find(s=>s.id===Number(id)&&s.active);
      if (!spool) throw Error('Bobine introuvable dans le stock actif.');
      destinationSpool=spool;slots=[];
      const dlg=modal();
      $('w3P23BTitle').textContent=`Destination · bobine #${spool.id}`;
      $('w3P23BHint').textContent=spool.workflow==='prepared'
        ? 'À peser : Stock ou support externe possibles. AMS sera disponible après la pesée et l’encodage NFC.'
        : 'Choisis un emplacement. Aucun changement sans confirmation.';
      $('w3P23BMessage').textContent=afterCreate
        ? 'Bobine créée. Sans nouveau choix, son emplacement de création est conservé (Stock par défaut).' : '';
      dlg.querySelector('input[value="stock"]').checked=true;
      dlg.querySelector('input[value="ams"]').disabled=true;
      $('w3P23BLabelWrap').hidden=true;$('w3P23BSlotWrap').hidden=true;
      $('w3P23BSave').disabled=false;
      if(!dlg.open)dlg.showModal();
      // Fetch slots only when valid NFC exists; failure never blocks Stock / external.
      if(spool.tagged && spool.workflow!=='prepared' && spool.workflow!=='weighed') await loadSlots(spool);
    } catch(error){window.alert('Destination indisponible : '+error.message);}
  }
  async function saveDestination() {
    if(locationBusy || !destinationSpool)return;
    const spool=destinationSpool,dlg=modal();
    const type=dlg.querySelector('input[name="w3P23BMode"]:checked')?.value || 'stock';
    const payload={spool_id:spool.id,location_type:type};
    if(type==='external'){
      payload.storage_location_label=$('w3P23BLabel').value.trim() || 'Porte-bobine extérieur';
    } else if(type==='ams'){
      if(spool.workflow==='prepared'||spool.workflow==='weighed'||!spool.tagged) return note('Pesée et double NFC requis pour AMS.');
      if(!window.w3RequireMatchingPrinter(window.w3SelectedPrinterId(), 'Affectation AMS'))return note('Imprimante Web différente de celle du Bridge.');
      const idx=$('w3P23BSlot').value;
      const slot=idx!=='' ? slots[Number(idx)] : null;
      if(!slot?.free)return note('Slot AMS occupé ou état non confirmé.');
      payload.ams_id=slot.ams_id;payload.tray_id=slot.tray_id;
      // No force: backend must reject occupied or unverifiable slots.
      payload.force=false;
      if(!window.confirm(`Configurer la bobine #${spool.id} dans ${slot.label} ?`))return;
    }
    locationBusy=true;$('w3P23BSave').disabled=true;note('Enregistrement…');
    try {
      const out=await readJson('/api/spool/assign-location',{
        method:'POST',headers:{'Content-Type':'application/json',...(await csrfHeader())},
        body:JSON.stringify(payload)
      });
      if(out.preset_needed){note('AMS non modifié : profil filament à associer dans Bambuddy avant affectation.');return;}
      note('Destination enregistrée.');
      await refresh();
      dlg.close();
    }catch(error){note('Échec : '+error.message+' — vérifie l’état avant de réessayer.');}
    finally{locationBusy=false;$('w3P23BSave').disabled=false;}
  }
  async function onCreated(e) {
    const id=e?.detail?.spoolId;
    if(!idOk(id))return;
    await refresh();
    openDestination(Number(id),true);
  }

  function boot() {
    if (!$('w3BamPanel') && !$('w3BambuddyPanel')) return;
    $('w3BamRefresh')?.addEventListener('click',refresh);
    let searchTimer = null;
    $('w3BamSearch')?.addEventListener('input', () => {
      clearTimeout(searchTimer);
      searchTimer = setTimeout(render, 130);
    });
    $('w3BamFilter')?.addEventListener('change',render);
    $('w3BamOpen')?.addEventListener('click',openBambuddy);
    $('w3BamList')?.addEventListener('click',e=>{const b=e.target.closest('[data-w3-p23b-id]');if(b)openDestination(Number(b.dataset.w3P23bId));});
    window.addEventListener('wylyn3d:p23b:created',onCreated);
    $('w3BamCreate')?.addEventListener('click',() => {
      window.wylynOpenTab?.('spools', {scrollTop:true});
      $('quickSpoolForm')?.scrollIntoView({behavior:'smooth', block:'start'});
    });
    window.addEventListener('wylyn3d:spools-changed',refresh);
    window.addEventListener('wylyn3d:tabchange',e => { if (e.detail?.tab==='bambuddy') refresh(); });
    // 20 s only while panel visible, no polling in background/mobile standby.
    window.setInterval(() => { if (!document.hidden && !$('w3BambuddyPanel')?.hidden) refresh(); }, 20000);
    document.addEventListener('visibilitychange', () => { if (!document.hidden && !$('w3BambuddyPanel')?.hidden) refresh(); });
    refresh();
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded',boot,{once:true});
  else boot();
})();
