/* Wylyn3D Phase 5A: account login pilot. No business API is blocked yet. */
(() => {
  'use strict';
  const $ = (id) => document.getElementById(id);
  let csrf = '';
  let busy = false;
  const authApi = async (route, options={}) => {
    const response = await fetch('/api/auth/web/' + route, {
      credentials: 'same-origin', cache: 'no-store', ...options,
    });
    let payload = {};
    try { payload = await response.json(); } catch (_) {}
    if (!response.ok) throw new Error(payload.detail || `Erreur HTTP ${response.status}`);
    return payload;
  };
  function show(message, error=false) {
    const target = $('w3WebAuthMessage');
    if (!target) return;
    target.textContent = message;
    target.dataset.error = error ? 'true' : 'false';
  }
  function render(data) {
    const form = $('w3WebAuthLogin');
    const logged = $('w3WebAuthLogged');
    const unset = $('w3WebAuthUnconfigured');
    const warning = $('w3WebAuthWarning');
    const user = $('w3WebAuthUser');
    if (!form) return;
    csrf = data.csrf || '';
    if (warning) warning.textContent = data.mode === 'phase5b-enforced' ? 'Phase 5B active : une session HTTPS est obligatoire pour les API Web. Le Waveshare garde son propre jeton.' : 'Phase 5B installée, en observation : les API Web ne sont pas encore bloquées. Activer depuis le N150 après avoir testé la connexion.';
    form.hidden = !data.configured || !!data.authenticated;
    logged.hidden = !data.authenticated;
    unset.hidden = !!data.configured;
    if (data.authenticated) {
      user.textContent = data.username || 'administrateur';
      const expires = $('w3WebAuthExpiry');
      if (expires) expires.textContent = data.expires_at ? 'Session valable jusqu’au ' + new Date(data.expires_at * 1000).toLocaleString('fr-FR') : ''; 
      show(data.mode === 'phase5b-enforced' ? 'Connecté : accès aux API Web protégées activé.' : 'Connecté. Phase 5B installée ; activation de la protection à effectuer sur le N150.');
    } else if (data.configured) {
      show('Compte prêt. Connecte-toi pour valider les sessions Web sur cet appareil.');
    } else {
      show('Compte non configuré. Le provisionnement doit être effectué localement sur le N150.');
    }
  }
  async function refresh() {
    try { render(await authApi('status')); }
    catch (error) { show('État de connexion indisponible : ' + error.message, true); }
  }
  async function login(event) {
    event.preventDefault();
    if (busy) return;
    if (window.location.protocol !== 'https:' && !['localhost', '127.0.0.1'].includes(window.location.hostname)) {
      show('Pour protéger ton mot de passe, ouvre W3D en HTTPS (par exemple ton adresse Tailscale), pas en HTTP local.', true);
      return;
    }
    busy = true;
    const button = $('w3WebAuthSubmit');
    button.disabled = true;
    try {
      const username = $('w3WebAuthName').value.trim();
      const password = $('w3WebAuthPassword').value;
      if (!username || !password) { show('Nom et mot de passe requis.', true); return; }
      const result = await authApi('login', {
        method: 'POST', headers: {'Content-Type':'application/json'},
        body: JSON.stringify({username,password,duration_days:Number($('w3WebAuthDays')?.value || 7)}),
      });
      $('w3WebAuthPassword').value = '';
      render({configured:true, authenticated:true, username:result.username, csrf:result.csrf});
      window.dispatchEvent(new Event('w3:web-auth-changed'));
      await refresh();
    } catch(error) {
      $('w3WebAuthPassword').value = '';
      show('Connexion refusée : ' + error.message, true);
    } finally { busy = false; button.disabled = false; }
  }
  async function logout() {
    if (busy) return;
    busy = true;
    $('w3WebAuthLogout').disabled = true;
    try {
      await authApi('logout', {method:'POST', headers:{'X-W3-CSRF':csrf}});
      render({configured:true, authenticated:false});
      window.dispatchEvent(new Event('w3:web-auth-changed'));
    } catch(error) { show('Déconnexion impossible : '+error.message, true); }
    finally { busy = false; $('w3WebAuthLogout').disabled = false; }
  }
  function boot() {
    const parent = $('wylynSettingsPanel');
    if (!parent || $('w3WebAuthPanel')) return;
    const section = document.createElement('section');
    section.id = 'w3WebAuthPanel';
    section.className = 'w3-web-auth';
    section.innerHTML = `
      <h3>Accès sécurisé au Web</h3>
      <p class="hint">Compte administrateur indépendant du jeton du Waveshare. Connexion en HTTPS uniquement ; session conservée côté Bridge.</p>
      <p class="w3-auth-warning" id="w3WebAuthWarning">Vérification du mode de protection…</p>
      <p id="w3WebAuthMessage" class="w3-auth-message" role="status" aria-live="polite">Vérification du compte…</p>
      <p id="w3WebAuthUnconfigured" class="hint" hidden>Pour créer le premier compte : exécuter le script CREER_COMPTE_WEB.sh sur le N150 en SSH, puis actualiser.</p>
      <form id="w3WebAuthLogin" hidden autocomplete="on">
        <label for="w3WebAuthName">Identifiant</label>
        <input id="w3WebAuthName" type="text" value="admin" autocomplete="username" required maxlength="60">
        <label for="w3WebAuthPassword">Mot de passe</label>
        <input id="w3WebAuthPassword" type="password" autocomplete="current-password" required minlength="12">
        <label for="w3WebAuthDays">Durée de la session sur cet appareil</label>
        <select id="w3WebAuthDays" aria-label="Durée de session">
          <option value="1">1 jour</option>
          <option value="7" selected>7 jours</option>
          <option value="30">30 jours</option>
        </select>
        <p class="hint">Passé ce délai, une nouvelle connexion sera demandée. Aucune session illimitée.</p>
        <button id="w3WebAuthSubmit" class="secondary" type="submit">Se connecter</button>
      </form>
      <div id="w3WebAuthLogged" hidden>
        <p>Connecté : <strong id="w3WebAuthUser"></strong></p>
        <p id="w3WebAuthExpiry" class="hint"></p>
        <button id="w3WebAuthLogout" type="button" class="secondary">Se déconnecter</button>
      </div>
      <button id="w3WebAuthRefresh" type="button" class="secondary">Actualiser l'état de connexion</button>
    `;
    parent.appendChild(section);
    $('w3WebAuthLogin').addEventListener('submit', login);
    $('w3WebAuthLogout').addEventListener('click', logout);
    $('w3WebAuthRefresh').addEventListener('click', refresh);
    refresh();
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', boot, {once:true});
  else boot();
})();
