/* W3 - Login prompt for expired/missing browser sessions.
   This module never reads the HttpOnly session cookie or station token. */
(() => {
  'use strict';
  const originalFetch = window.fetch.bind(window);
  let overlay = null;
  let pending = false;
  let knownProtected = false;
  let lastCheck = 0;
  let checkPending = null;
  const $ = (id) => document.getElementById(id);

  function isAuthApi(input) {
    try {
      const url = new URL(input instanceof Request ? input.url : input, window.location.href);
      return url.origin === location.origin && url.pathname.startsWith('/api/auth/');
    } catch (_) { return false; }
  }
  function isOwnApi(input) {
    try {
      const url = new URL(input instanceof Request ? input.url : input, window.location.href);
      return url.origin === location.origin && url.pathname.startsWith('/api/') && !url.pathname.startsWith('/api/auth/');
    } catch (_) { return false; }
  }
  function draw() {
    if (overlay) return;
    overlay = document.createElement('div');
    overlay.id = 'w3-session-overlay';
    overlay.hidden = true;
    overlay.setAttribute('role', 'dialog');
    overlay.setAttribute('aria-modal', 'true');
    overlay.setAttribute('aria-labelledby', 'w3SessionHeading');
    overlay.innerHTML = `
      <div class="w3-session-dialog">
        <h2 id="w3SessionHeading">⚠ Connexion requise</h2>
        <p class="w3-session-reason">Votre session Web est absente ou a expiré. Connectez-vous pour retrouver les pipelines, MakerWorld et les autres fonctions de W3D Station.</p>
        <p class="w3-session-hint">Il ne s'agit pas d'une panne du Bridge ou de Bambuddy. Le Waveshare reste indépendant.</p>
        <form id="w3SessionQuickLogin" autocomplete="on">
          <label for="w3SessionName">Identifiant</label>
          <input id="w3SessionName" value="admin" autocomplete="username" required maxlength="60">
          <label for="w3SessionPassword">Mot de passe</label>
          <input id="w3SessionPassword" type="password" autocomplete="current-password" required maxlength="256">
          <label for="w3SessionDays">Rester connecté sur cet appareil</label>
          <select id="w3SessionDays">
            <option value="1">1 jour</option>
            <option value="7" selected>7 jours</option>
            <option value="30">30 jours</option>
          </select>
          <button type="submit" id="w3SessionSubmit">Se connecter</button>
        </form>
        <p id="w3SessionError" role="alert" aria-live="polite"></p>
        <button type="button" id="w3SessionCheck" class="w3-session-secondary">Vérifier la connexion</button>
      </div>`;
    document.body.appendChild(overlay);
    $('w3SessionQuickLogin').addEventListener('submit', login);
    $('w3SessionCheck').addEventListener('click', () => checkStatus(true));
  }
  function notice(message) {
    const el = $('w3SessionError');
    if (el) el.textContent = message || '';
  }
  function openPrompt() {
    if (!knownProtected) return;
    draw();
    overlay.hidden = false;
    document.body.classList.add('w3-session-locked');
  }
  function closePrompt() {
    if (!overlay) return;
    overlay.hidden = true;
    document.body.classList.remove('w3-session-locked');
    notice('');
  }
  async function login(event) {
    event.preventDefault();
    if (pending) return;
    if (location.protocol !== 'https:') {
      notice('Ouvrez W3D Station depuis son adresse HTTPS pour saisir votre mot de passe.');
      return;
    }
    pending = true;
    const submit = $('w3SessionSubmit');
    submit.disabled = true;
    notice('Connexion en cours…');
    try {
      const res = await originalFetch('/api/auth/web/login', {
        method: 'POST', credentials: 'same-origin', cache: 'no-store',
        headers: {'Content-Type': 'application/json'},
        body: JSON.stringify({
          username: $('w3SessionName').value.trim(),
          password: $('w3SessionPassword').value,
          duration_days: Number($('w3SessionDays').value),
        }),
      });
      let payload = {};
      try { payload = await res.json(); } catch (_) {}
      $('w3SessionPassword').value = '';
      if (!res.ok) throw new Error(payload.detail || `HTTP ${res.status}`);
      window.dispatchEvent(new Event('w3:web-auth-changed'));
      // Recreate websocket and repeat all requests that previously received 401.
      location.reload();
    } catch (error) {
      $('w3SessionPassword').value = '';
      notice('Connexion impossible : ' + error.message);
    } finally {
      pending = false;
      submit.disabled = false;
    }
  }
  async function checkStatus(force=false) {
    const now = Date.now();
    if (checkPending) return checkPending;
    if (!force && now - lastCheck < 30000) return;
    lastCheck = now;
    checkPending = originalFetch('/api/auth/web/status', {
      credentials: 'same-origin', cache: 'no-store',
    }).then(async (response) => {
      if (!response.ok) return;
      const status = await response.json();
      knownProtected = status.business_apis_protected === true;
      if (knownProtected && status.configured && !status.authenticated) {
        openPrompt();
      } else if (status.authenticated || !knownProtected) {
        closePrompt();
      }
    }).catch(() => {
      // A network failure is not evidence of session expiry.
      // Do not display an authentication error for Bridge downtime.
    }).finally(() => { checkPending = null; });
    return checkPending;
  }

  window.fetch = async function(input, init) {
    const response = await originalFetch(input, init);
    if (response.status === 401 && isOwnApi(input)) {
      // A protected API refused the request. Don't conflate other 401s
      // with expiry until the public auth status endpoint confirms it.
      await checkStatus(true);
    }
    return response;
  };
  function boot() {
    draw();
    checkStatus(true);
    document.addEventListener('visibilitychange', () => {
      if (!document.hidden) checkStatus(true);
    });
    window.addEventListener('focus', () => checkStatus());
    window.addEventListener('w3:web-auth-changed', () => checkStatus(true));
    // Quiet background checks while page is open, without firing during sleep.
    setInterval(() => { if (!document.hidden) checkStatus(); }, 120000);
  }
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', boot, {once:true});
  } else boot();
})();
