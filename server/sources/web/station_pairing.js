/* W3 Phase 5D-A: admin approves short pairing code displayed by a future station.
 * Never reads or displays the Waveshare bearer token. Requires Web HTTPS session.
 */
(() => {
  'use strict';
  const $ = (id) => document.getElementById(id);
  let busy = false;
  let csrf = '';
  const api = async (path, options={}) => {
    const res = await fetch(path, {credentials:'same-origin', cache:'no-store', ...options});
    let body = {};
    try { body = await res.json(); } catch (_) {}
    if (!res.ok) throw new Error(body.detail || `HTTP ${res.status}`);
    return body;
  };
  function status(msg, bad=false) {
    const el=$('w3PairNotice');
    if (el) {el.textContent=msg; el.dataset.error=bad?'true':'false';}
  }
  function entry(station) {
    const row=document.createElement('div');
    row.className='w3-pair-item';
    const text=document.createElement('span');
    const seen = station.last_seen_at ? new Date(station.last_seen_at * 1000) : null;
    const valid = seen && !Number.isNaN(seen.getTime());
    text.textContent=`${station.name} · n°${station.id} · ` +
      (valid ? `Dernier appel : ${seen.toLocaleString('fr-FR')}` : 'Aucun appel avec ce jeton observé');
    row.appendChild(text);
    const button=document.createElement('button');
    button.type='button';button.textContent='Révoquer';button.className='secondary';
    button.addEventListener('click',async()=>{
      if (!confirm(`Révoquer cette station (${station.name}) ? Elle ne pourra plus contacter le Bridge avec son jeton.`)) return;
      try {
        button.disabled=true;
        await api(`/api/auth/web/stations/${station.id}/revoke`, {method:'POST', headers:{'X-W3-CSRF':csrf}});
        status('Station révoquée.'); await refresh();
      } catch(err) { status(err.message, true); button.disabled=false; }
    });
    row.appendChild(button);
    return row;
  }
  async function refresh() {
    const pane=$('w3PairPanel');
    if (!pane) return;
    try {
      const auth=await api('/api/auth/web/status');
      pane.hidden=!auth.authenticated;
      if (!auth.authenticated) return;
      csrf=auth.csrf||'';
      const listing=await api('/api/auth/web/stations');
      const target=$('w3PairList');
      target.replaceChildren();
      if (!listing.stations || !listing.stations.length) {
        const empty=document.createElement('p');
        empty.className='hint';
        empty.textContent='Aucune nouvelle station associée.';
        target.appendChild(empty);
      } else listing.stations.forEach(s=>target.appendChild(entry(s)));
      const legacy=document.createElement('p');
      legacy.className='hint';
      legacy.textContent=listing.legacy_station
        ? 'Ancien jeton partagé : encore autorisé. La désactivation s’effectue depuis le N150, après vérification.'
        : 'Ancien jeton partagé : désactivé. Seuls les jetons individuels autorisés restent valides.';
      target.appendChild(legacy);
    } catch(err) {status('Association indisponible : '+err.message,true);}
  }
  async function approve(ev) {
    ev.preventDefault();
    if (busy) return;
    if (location.protocol!=='https:' && !['localhost','127.0.0.1'].includes(location.hostname)) {
      status('Ouvre le Web en HTTPS pour associer une station.',true);return;
    }
    const code=$('w3PairCode').value.replace(/\s/g,'');
    const name=$('w3PairName').value.trim();
    if (!/^\d{8}$/.test(code)) { status('Saisis les 8 chiffres affichés sur le Waveshare.',true);return; }
    busy=true; $('w3PairApprove').disabled=true;
    try {
      const result=await api('/api/auth/web/station-pair/approve', {
        method:'POST', headers:{'Content-Type':'application/json','X-W3-CSRF':csrf},
        body:JSON.stringify({code,name}),
      });
      $('w3PairCode').value='';
      status(`Station « ${result.name} » autorisée. Son jeton reste dans la mémoire de l'appareil.`);
      await refresh();
    } catch(err) {status('Appairage non effectué : '+err.message,true);}
    finally {busy=false;$('w3PairApprove').disabled=false;}
  }
  function boot() {
    if ($('w3PairPanel'))return;
    const parent=$('wylynSettingsPanel');
    if(!parent)return;
    const section=document.createElement('section');
    section.id='w3PairPanel';section.className='w3-station-pair';section.hidden=true;
    section.innerHTML=`
      <h3>Stations associées</h3>
      <p class="hint">Le Waveshare V1.8.92 peut afficher un code de 8 chiffres pour associer ou remplacer son identité.</p>
      <p class="hint">Ne révoquez pas la station en service. Vous pouvez vérifier sa dernière activité ci-dessous.</p>
      <form id="w3PairForm">
        <label for="w3PairCode">Code affiché sur le Waveshare</label>
        <input id="w3PairCode" type="text" inputmode="numeric" pattern="[0-9]{8}" maxlength="8" autocomplete="off" placeholder="8 chiffres" required>
        <label for="w3PairName">Nom de la station (facultatif)</label>
        <input id="w3PairName" type="text" maxlength="48" placeholder="Ex. Station atelier">
        <button type="submit" id="w3PairApprove" class="secondary">Autoriser cette station</button>
      </form>
      <p id="w3PairNotice" role="status" aria-live="polite"></p>
      <div id="w3PairList"></div>
      <button type="button" id="w3PairRefresh" class="secondary">Actualiser les stations associées</button>`;
    parent.appendChild(section);
    $('w3PairForm').addEventListener('submit',approve);
    $('w3PairRefresh').addEventListener('click',refresh);
    window.addEventListener('w3:web-auth-changed',refresh);
    refresh();
  }
  if(document.readyState==='loading')document.addEventListener('DOMContentLoaded',boot,{once:true});
  else boot();
})();
