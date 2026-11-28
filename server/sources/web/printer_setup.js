/* Choix local de l'imprimante W3D. Ne remplace pas encore config.json du Bridge. */
(() => {
  'use strict';
  const KEY = 'wylyn3d.printerId';
  const ENABLED = 'wylyn3d.enabledPrinters';
  let known = [];
  let fallback = 0;
  let loaded = false;
  function selected() {
    let value = null;
    try { value = localStorage.getItem(KEY); } catch (_) {}
    const id = Number(value);
    if (loaded && known.length) {
      return known.some(p => Number(p.id) === id) ? id :
        (known.some(p => Number(p.id) === fallback) ? fallback : Number(known[0].id));
    }
    return Number.isInteger(id) && id > 0 && value !== null ? id : fallback;
  }
  window.w3SelectedPrinterId = selected;
  window.w3PrinterSelectionReady = () => loaded && known.length > 0;
  window.w3BridgePrinterId = () => fallback;
  window.w3RequireMatchingPrinter = (requested, operation) => {
    if (!loaded || !known.length) {
      window.alert('Liste des imprimantes indisponible. Vérifie les Réglages puis actualise la page.');
      return false;
    }
    const id = Number(requested), chosen = selected();
    if (!Number.isInteger(id) || id <= 0 || !known.some(p => Number(p.id) === id) || id !== chosen) {
      const item = known.find(p => Number(p.id) === chosen);
      window.alert(`Action ${operation || ''} bloquée : imprimante du travail #${id || '?'} différente de la sélection ${item?.name || 'inconnue'} (#${chosen}). Choisis la bonne imprimante dans Réglages.`);
      return false;
    }
    return true;
  };
  window.w3RequireBridgePrinter = (operation) => {
    if (!window.w3RequireMatchingPrinter(selected(), operation)) return false;
    if (selected() !== fallback) {
      window.alert('Cette préparation/démarrage passe encore par le pipeline Bridge configuré pour l’imprimante #' + fallback + '. Par sécurité, le pipeline multi-imprimantes reste désactivé. Sélectionne l’imprimante Bridge dans Réglages.');
      return false;
    }
    return true;
  };
  const $ = (id) => document.getElementById(id);
  function render() {
    const select = $('w3PrinterSelect');
    if (!select) return;
    const previous = selected();
    select.replaceChildren();
    for (const p of known) {
      const option = document.createElement('option');
      option.value = String(p.id);
      option.textContent = `${p.name}${p.model ? ` · ${p.model}` : ''} (#${p.id})`;
      select.appendChild(option);
    }
    if (!known.length) {
      const o = document.createElement('option'); o.value = String(fallback); o.textContent = "Aucune imprimante configurée"; select.appendChild(o);
    }
    const choice = known.some(p => Number(p.id) === previous) ? previous : Number(known[0]?.id || fallback);
    select.value = String(choice);
    $('w3PrinterSelected').textContent = known.length ? `Imprimante active : ${known.find(p => Number(p.id) === choice)?.name || '#'+choice} (#${choice}) · Pipeline Bridge #${fallback}` : 'Aucune imprimante ajoutée dans Bambuddy ; impression désactivée.';
    $('w3PrinterNotice').textContent = known.length ? 'Caméra, éclairage et commandes directes utilisent cette imprimante. La préparation et le lancement MakerWorld restent limités à l’imprimante configurée dans le Bridge, par sécurité.' : 'Commencez par enregistrer votre imprimante dans Bambuddy. Ne connectez aucune imprimante de production à ce laboratoire.';
  }
  async function refresh() {
    try {
      const response = await fetch('/api/w3/printers', {cache:'no-store'});
      if (!response.ok) throw Error(`HTTP ${response.status}`);
      const data = await response.json();
      fallback = Number(data.bridge_default_printer_id) || 0;
      known = Array.isArray(data.printers) ? data.printers.filter(p=>Number.isInteger(Number(p.id)) && Number(p.id)>0) : [];
      loaded = true;
      render();
      window.dispatchEvent(new CustomEvent('wylyn3d:printerchange',{detail:{printer_id:selected()}}));
    } catch(error) {
      loaded = false; known = []; render();
      $('w3PrinterNotice').textContent = `Liste Bambuddy indisponible (${error.message}). Aucun réglage du Bridge n'a été modifié.`;
    }
  }
  function boot() {
    const parent = $('wylynSettingsPanel');
    if (!parent) return;
    const section = document.createElement('section');
    section.className = 'w3-printer-settings';
    section.innerHTML = `<h3>Imprimantes Bambuddy</h3><p class="hint">Choisir l'imprimante de référence de cette interface (PC / smartphone).</p>
      <label for="w3PrinterSelect">Imprimante sélectionnée</label>
      <select id="w3PrinterSelect"></select>
      <p class="hint" id="w3PrinterSelected">Chargement…</p>
      <p class="hint" id="w3PrinterNotice"></p>
      <button type="button" class="secondary" id="w3PrinterRefresh">Actualiser les imprimantes</button>
      <h3>Ouvrir Bambuddy</h3><p class="hint">L'adresse externe est mémorisée uniquement sur ce navigateur, pour permettre LAN ou Tailscale.</p>
      <label for="w3BambuddyUrl">Adresse Bambuddy</label>
      <input id="w3BambuddyUrl" type="url" placeholder="http://adresse-bambuddy:port">
      <button type="button" class="secondary" id="w3BambuddySave">Enregistrer l'adresse</button>`;
    parent.appendChild(section);
    $('w3PrinterSelect').addEventListener('change',(event)=>{
      const id=Number(event.target.value);
      if (!known.some(p => Number(p.id) === id)) return;
      try { localStorage.setItem(KEY, String(id)); } catch (_) {}
      $('w3PrinterSelected').textContent = `Imprimante active : ${known.find(p => Number(p.id) === id)?.name || '#'+id} (#${id}) · Pipeline Bridge #${fallback}`;
      window.dispatchEvent(new CustomEvent('wylyn3d:printerchange',{detail:{printer_id:id}}));
    });
    $('w3PrinterRefresh').addEventListener('click',refresh);
    try { $('w3BambuddyUrl').value = localStorage.getItem('wylyn3d.bambuddyUrl') || ''; } catch (_) {}
    $('w3BambuddySave').addEventListener('click',()=>{
      const val = $('w3BambuddyUrl').value.trim();
      try {
        const u = new URL(val);
        if (!['http:','https:'].includes(u.protocol) || !u.hostname || u.username || u.password) throw Error();
        localStorage.setItem('wylyn3d.bambuddyUrl',u.href);
        window.dispatchEvent(new CustomEvent('wylyn3d:bambuddy-url-changed'));
        window.alert('Adresse Bambuddy enregistrée sur cet appareil.');
      } catch (_) { window.alert('Adresse invalide : http:// ou https:// requis, sans identifiants intégrés.'); }
    });
    refresh();
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded',boot,{once:true});
  else boot();
})();
