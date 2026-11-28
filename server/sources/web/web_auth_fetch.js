/* W3 Phase 5B: add CSRF only for same-origin, mutating /api business calls.
   Session cookies remain HttpOnly, browser never receives the station token. */
(() => {
  'use strict';
  const nativeFetch = window.fetch.bind(window);
  let inflight = null;
  let currentCsrf = '';
  async function csrf() {
    if (currentCsrf) return currentCsrf;
    if (!inflight) {
      inflight = nativeFetch('/api/auth/web/status', {
        credentials: 'same-origin', cache: 'no-store',
      }).then(async r => {
        if (!r.ok) return '';
        const d = await r.json();
        return d.authenticated ? (d.csrf || '') : '';
      }).catch(() => '').finally(() => {inflight = null;});
    }
    const v = await inflight;
    currentCsrf = v;
    return v;
  }
  window.addEventListener('w3:web-auth-changed', () => { currentCsrf=''; });
  window.fetch = async function (input, init) {
    const method = String((init && init.method) ||
      (input instanceof Request ? input.method : 'GET')).toUpperCase();
    if (!['POST','PUT','PATCH','DELETE'].includes(method)) {
      return nativeFetch(input, init);
    }
    let u;
    try { u = new URL(input instanceof Request ? input.url : input, location.href); }
    catch (_) { return nativeFetch(input, init); }
    if (u.origin !== location.origin || !u.pathname.startsWith('/api/') ||
        u.pathname.startsWith('/api/auth/')) {
      return nativeFetch(input, init);
    }
    const token = await csrf();
    if (!token) return nativeFetch(input, init);
    // The Request constructor merges Request headers + caller options without
    // losing streaming bodies, credentials or browser security metadata.
    const req = new Request(input, init);
    const headers = new Headers(req.headers);
    headers.set('X-W3-CSRF', token);
    return nativeFetch(new Request(req, {headers}));
  };
})();
