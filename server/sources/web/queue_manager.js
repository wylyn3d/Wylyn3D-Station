// WYLYN3D_BAMBUDDY_QUEUE_MANAGER_UI_V1
(function () {
  "use strict";

  const MANAGER_ID = "wylyn3dQueueManagerV1";
  const STYLE_ID = "wylyn3dQueueManagerStyleV1";
  const START_ID = "wylyn3dStartProgressV1";
  const QUEUE_POLL_MS = 4500;
  const TERMINAL_STATES = new Set([
    "completed",
    "cancelled",
    "canceled",
    "failed",
    "stopped",
    "deleted",
  ]);
  const IDLE_PRINTER_STATES = new Set([
    "finish",
    "finished",
    "idle",
    "ready",
    "completed",
    "stopped",
  ]);

  let pendingItems = [];
  let printerSnapshot = null;
  let previousPendingIds = null;
  let refreshTimer = null;
  let startHideTimer = null;

  function escapeHtml(value) {
    return String(value ?? "")
      .replaceAll("&", "&amp;")
      .replaceAll("<", "&lt;")
      .replaceAll(">", "&gt;")
      .replaceAll('"', "&quot;")
      .replaceAll("'", "&#039;");
  }

  async function api(path, options = {}) {
    const response = await fetch(path, {
      cache: "no-store",
      headers: {
        "Accept": "application/json",
        ...(options.body ? {"Content-Type": "application/json"} : {}),
        ...(options.headers || {}),
      },
      ...options,
    });

    let body = {};
    try {
      body = await response.json();
    }
    catch (_) {
      body = {};
    }

    if (!response.ok) {
      throw new Error(
        body?.detail ||
        body?.message ||
        `Erreur HTTP ${response.status}`
      );
    }
    return body;
  }

  function normalizeItems(payload) {
    if (Array.isArray(payload)) return payload;
    if (!payload || typeof payload !== "object") return [];
    for (const key of ["items", "queue", "results", "data"]) {
      if (Array.isArray(payload[key])) return payload[key];
    }
    return [];
  }

  function itemName(item) {
    return String(
      item?.archive_name ||
      item?.library_file_name ||
      item?.filename ||
      `Fichier #${item?.id || "?"}`
    );
  }

  function formatDuration(seconds) {
    const value = Number(seconds);
    if (!Number.isFinite(value) || value <= 0) return "durée inconnue";
    const totalMinutes = Math.max(1, Math.round(value / 60));
    const hours = Math.floor(totalMinutes / 60);
    const minutes = totalMinutes % 60;
    if (!hours) return `${minutes} min`;
    return `${hours} h ${String(minutes).padStart(2, "0")}`;
  }

  function isPending(item) {
    const state = String(item?.status || "").trim().toLowerCase();
    return state === "pending";
  }

  function sortQueue(items) {
    return [...items].sort((left, right) => {
      const leftPosition = Number(left?.position);
      const rightPosition = Number(right?.position);
      const a = Number.isFinite(leftPosition) ? leftPosition : 999999;
      const b = Number.isFinite(rightPosition) ? rightPosition : 999999;
      return a - b || Number(left?.id || 0) - Number(right?.id || 0);
    });
  }

  function printerBusy() {
    const printer = printerSnapshot?.printer || {};
    if (printer?.connected === false) return true;

    const queueState = String(
      printerSnapshot?.queue?.status || ""
    ).trim().toLowerCase();
    if (["printing", "running", "paused", "pausing"].includes(queueState)) {
      return true;
    }

    const state = String(printer?.state || "").trim().toLowerCase();
    if (!state) return Boolean(printerSnapshot?.active);
    return !IDLE_PRINTER_STATES.has(state);
  }

  function printerStatusLabel() {
    // W3_P27G_NO_PHANTOM_AMS_20261028
    if (Number(window.w3BridgePrinterId?.() ?? 0) <= 0) {
      return "Aucune imprimante configurée";
    }
    const printer = printerSnapshot?.printer || {};
    if (printer?.connected === false) return "P1S déconnectée";
    const state = String(printer?.state || "").trim();
    if (!state) return "état P1S inconnu";
    if (printerBusy()) return `P1S occupée — ${state}`;
    if (printer?.awaiting_plate_clear === true) {
      return "P1S disponible après libération du plateau";
    }
    return `P1S disponible — ${state}`;
  }

  function ensureStyle() {
    if (document.getElementById(STYLE_ID)) return;
    const style = document.createElement("style");
    style.id = STYLE_ID;
    style.textContent = `
      #queueList { display: none !important; }

      #${MANAGER_ID} {
        display: grid;
        gap: 14px;
        margin-top: 14px;
      }

      #${MANAGER_ID} .wylyn-qm-summary {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 14px;
        padding: 16px;
        border: 1px solid #354454;
        border-radius: 18px;
        background: #111820;
      }

      #${MANAGER_ID} .wylyn-qm-title {
        margin: 0 0 4px;
        font-size: 1.05rem;
        font-weight: 900;
      }

      #${MANAGER_ID} .wylyn-qm-note,
      #${MANAGER_ID} .wylyn-qm-latest,
      #${MANAGER_ID} .wylyn-qm-status {
        margin: 3px 0 0;
        color: #aeb9c7;
        line-height: 1.35;
      }

      #${MANAGER_ID} .wylyn-qm-latest {
        color: #8fd7ff;
        font-weight: 750;
      }

      #${MANAGER_ID} .wylyn-qm-summary-actions,
      #${MANAGER_ID} .wylyn-qm-actions {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        gap: 8px;
      }

      #${MANAGER_ID} button,
      #${MANAGER_ID} .wylyn-qm-link {
        min-height: 42px;
        padding: 9px 14px;
        border: 1px solid #46576a;
        border-radius: 12px;
        background: #17212b;
        color: #f4f7fb;
        font: inherit;
        font-weight: 800;
        text-decoration: none;
        cursor: pointer;
      }

      #${MANAGER_ID} button:hover,
      #${MANAGER_ID} .wylyn-qm-link:hover {
        border-color: #4db5f5;
      }

      #${MANAGER_ID} button:disabled {
        opacity: .42;
        cursor: default;
      }

      #${MANAGER_ID} .wylyn-qm-list {
        display: grid;
        gap: 10px;
      }

      #${MANAGER_ID} .wylyn-qm-empty,
      #${MANAGER_ID} .wylyn-qm-error {
        padding: 18px;
        border: 1px dashed #46576a;
        border-radius: 16px;
        color: #bdc7d4;
      }

      #${MANAGER_ID} .wylyn-qm-error {
        border-color: #a94848;
        color: #ffb8b8;
      }

      #${MANAGER_ID} .wylyn-qm-item {
        display: grid;
        grid-template-columns: minmax(0, 1fr) auto;
        gap: 14px;
        align-items: center;
        padding: 15px 16px;
        border: 1px solid #344250;
        border-radius: 16px;
        background: #0f151b;
      }

      #${MANAGER_ID} .wylyn-qm-item.is-next {
        border-color: #18844d;
        box-shadow: inset 4px 0 0 #18c568;
      }

      #${MANAGER_ID} .wylyn-qm-name {
        margin: 0 0 5px;
        font-weight: 900;
        overflow-wrap: anywhere;
      }

      #${MANAGER_ID} .wylyn-qm-meta {
        color: #9fb0c2;
        line-height: 1.4;
      }

      #${MANAGER_ID} .wylyn-qm-position {
        display: inline-flex;
        margin-right: 8px;
        color: #4de58d;
        font-weight: 900;
      }

      #${MANAGER_ID} .wylyn-qm-start {
        border-color: #159457;
        background: #0f6c3e;
      }

      #${MANAGER_ID} .wylyn-qm-delete {
        border-color: #8a3f3f;
        background: #4b2020;
      }

      #${START_ID} {
        position: fixed;
        z-index: 1650;
        top: 90px;
        left: 50%;
        display: none;
        width: min(620px, calc(100vw - 28px));
        transform: translateX(-50%);
        padding: 16px 18px;
        border: 1px solid #4a9bd0;
        border-radius: 18px;
        background: rgba(13, 25, 35, .98);
        color: #f4f8fc;
        box-shadow: 0 18px 55px rgba(0, 0, 0, .5);
      }

      #${START_ID}.is-visible { display: block; }
      #${START_ID}.is-success { border-color: #24bd6a; }
      #${START_ID}.is-error { border-color: #ef5350; }

      #${START_ID} .wylyn-start-title {
        margin: 0 0 5px;
        font-weight: 950;
      }

      #${START_ID} .wylyn-start-message {
        margin: 0;
        color: #c5d1dd;
      }

      #${START_ID} .wylyn-start-pulse {
        display: inline-block;
        width: 10px;
        height: 10px;
        margin-right: 9px;
        border-radius: 999px;
        background: #4db5f5;
        box-shadow: 0 0 0 0 rgba(77, 181, 245, .6);
        animation: wylyn-qm-pulse 1.4s infinite;
      }

      #${START_ID}.is-success .wylyn-start-pulse {
        background: #24bd6a;
        animation: none;
      }

      #${START_ID}.is-error .wylyn-start-pulse {
        background: #ef5350;
        animation: none;
      }

      @keyframes wylyn-qm-pulse {
        70% { box-shadow: 0 0 0 10px rgba(77, 181, 245, 0); }
        100% { box-shadow: 0 0 0 0 rgba(77, 181, 245, 0); }
      }

      @media (max-width: 760px) {
        #${MANAGER_ID} .wylyn-qm-summary,
        #${MANAGER_ID} .wylyn-qm-item {
          grid-template-columns: 1fr;
          align-items: stretch;
        }

        #${MANAGER_ID} .wylyn-qm-summary {
          display: grid;
        }

        #${MANAGER_ID} .wylyn-qm-actions > * {
          flex: 1 1 auto;
        }

        #${START_ID} { top: 76px; }
      }
    `;
    document.head.appendChild(style);
  }

  function ensureStartBanner() {
    let banner = document.getElementById(START_ID);
    if (banner) return banner;
    banner = document.createElement("aside");
    banner.id = START_ID;
    banner.setAttribute("role", "status");
    banner.setAttribute("aria-live", "polite");
    banner.innerHTML = `
      <p class="wylyn-start-title">
        <span class="wylyn-start-pulse" aria-hidden="true"></span>
        <span class="wylyn-start-title-text">Préparation de l’impression</span>
      </p>
      <p class="wylyn-start-message"></p>
    `;
    document.body.appendChild(banner);
    return banner;
  }

  function showStartProgress(detail = {}) {
    ensureStyle();
    const banner = ensureStartBanner();
    const state = String(detail?.state || "preparing");
    const title = banner.querySelector(".wylyn-start-title-text");
    const message = banner.querySelector(".wylyn-start-message");

    clearTimeout(startHideTimer);
    banner.classList.add("is-visible");
    banner.classList.toggle("is-success", state === "printing");
    banner.classList.toggle("is-error", state === "error");

    if (state === "printing") {
      title.textContent = "Impression démarrée";
    }
    else if (state === "error") {
      title.textContent = "Démarrage en attente";
    }
    else if (state === "queued") {
      title.textContent = "Conservé dans la file d’attente";
    }
    else if (state === "transmitted") {
      title.textContent = "Démarrage transmis";
    }
    else {
      title.textContent = "Préparation de l’impression";
    }

    message.textContent = detail?.message || "Demande acceptée par Bambuddy…";

    const managerStatus = document.querySelector(
      `#${MANAGER_ID} .wylyn-qm-status`
    );
    if (managerStatus) managerStatus.textContent = message.textContent;

    if (state === "queued") {
      startHideTimer = setTimeout(() => {
        banner.classList.remove("is-visible");
      }, 12000);
    }
    else if (state === "printing") {
      startHideTimer = setTimeout(() => {
        banner.classList.remove("is-visible");
      }, 8000);
    }
    else if (state === "transmitted") {
      startHideTimer = setTimeout(() => {
        banner.classList.remove("is-visible");
      }, 14000);
    }
  }

  function managerNode() {
    return document.getElementById(MANAGER_ID);
  }

  function ensureManager() {
    let manager = managerNode();
    if (manager) return manager;

    const queueList = document.getElementById("queueList");
    if (!queueList || !queueList.parentElement) return null;

    ensureStyle();
    manager = document.createElement("div");
    manager.id = MANAGER_ID;
    manager.innerHTML = `
      <div class="wylyn-qm-summary">
        <div>
          <p class="wylyn-qm-title">File d’attente Bambuddy</p>
          <p class="wylyn-qm-note">
            Démarrage manuel : aucune impression suivante ne part automatiquement.
          </p>
          <p class="wylyn-qm-latest">Chargement de la file…</p>
          <p class="wylyn-qm-status">Lecture de l’état de la P1S…</p>
        </div>
        <div class="wylyn-qm-summary-actions">
          <button type="button" data-action="refresh">Actualiser</button>
          <a
            class="wylyn-qm-link"
            data-role="advanced-link"
            href="#" aria-disabled="true"
            target="_blank"
            rel="noopener"
          >Bambuddy avancé (réseau local)</a>
        </div>
      </div>
      <div class="wylyn-qm-list" aria-live="polite"></div>
    `;

    queueList.parentElement.insertBefore(manager, queueList);
    manager.addEventListener("click", handleClick);
    return manager;
  }

  function showManagerError(message) {
    const manager = ensureManager();
    if (!manager) return;
    const list = manager.querySelector(".wylyn-qm-list");
    list.innerHTML = `<div class="wylyn-qm-error">${escapeHtml(message)}</div>`;
  }

  function renderQueue() {
    const manager = ensureManager();
    if (!manager) return;

    const list = manager.querySelector(".wylyn-qm-list");
    const latest = manager.querySelector(".wylyn-qm-latest");
    const status = manager.querySelector(".wylyn-qm-status");

    status.textContent = printerStatusLabel();

    if (!pendingItems.length) {
      latest.textContent = "Aucun fichier en attente.";
      list.innerHTML = `
        <div class="wylyn-qm-empty">
          La file manuelle Bambuddy est vide.
        </div>
      `;
      return;
    }

    const newest = [...pendingItems].sort((left, right) => {
      const a = Date.parse(left?.created_at || "") || Number(left?.id || 0);
      const b = Date.parse(right?.created_at || "") || Number(right?.id || 0);
      return b - a;
    })[0];

    latest.textContent = `${pendingItems.length} fichier${pendingItems.length > 1 ? "s" : ""} en attente · dernier ajout : ${itemName(newest)} — position ${newest?.position ?? "?"}`;

    const busy = printerBusy();
    list.innerHTML = pendingItems.map((item, index) => {
      const id = Number(item?.id || 0);
      const position = item?.position ?? index + 1;
      const first = index === 0;
      const launchDisabled = !first || busy;
      const launchLabel = !first
        ? "En attente de son tour"
        : busy
          ? "Après l’impression en cours"
          : "Vérifier et imprimer";
      const grams = Number(item?.filament_used_grams);
      const meta = [
        formatDuration(item?.print_time_seconds),
        Number.isFinite(grams) && grams > 0 ? `${grams.toFixed(1)} g` : "poids inconnu",
        item?.filament_type || "matière inconnue",
        item?.bed_type || "plateau inconnu",
      ].join(" · ");

      return `
        <article class="wylyn-qm-item${first ? " is-next" : ""}" data-item-id="${id}">
          <div>
            <p class="wylyn-qm-name">
              <span class="wylyn-qm-position">#${escapeHtml(position)}</span>
              ${escapeHtml(itemName(item))}
            </p>
            <div class="wylyn-qm-meta">${escapeHtml(meta)}</div>
          </div>
          <div class="wylyn-qm-actions">
            <button type="button" data-action="up" data-id="${id}" ${index === 0 ? "disabled" : ""} title="Monter dans la file">↑</button>
            <button type="button" data-action="down" data-id="${id}" ${index === pendingItems.length - 1 ? "disabled" : ""} title="Descendre dans la file">↓</button>
            <button class="wylyn-qm-start" type="button" data-action="start" data-id="${id}" ${launchDisabled ? "disabled" : ""}>${escapeHtml(launchLabel)}</button>
            <button class="wylyn-qm-delete" type="button" data-action="delete" data-id="${id}">Retirer</button>
          </div>
        </article>
      `;
    }).join("");
  }

  // WYLYN3D_PORTABLE_NETWORK_PHASE2: aucun lien prive code en dur.
  function validBambuddyUrl(raw) {
    try {
      const value = new URL(String(raw || ''));
      if (!['http:', 'https:'].includes(value.protocol) ||
          !value.hostname || value.username || value.password) return null;
      return value;
    } catch (_) { return null; }
  }

  async function loadAdvancedLink() {
    const link = document.querySelector(`#${MANAGER_ID} [data-role="advanced-link"]`);
    if (!link) return;
    let candidate = '';
    try { candidate = localStorage.getItem('wylyn3d.bambuddyUrl') || ''; } catch (_) {}
    let address = validBambuddyUrl(candidate);
    if (!address) {
      try {
        const info = await api('/api/mobile/queue-manager/info');
        address = validBambuddyUrl(info?.bambuddy_url);
      } catch (_) { /* Bambuddy indisponible, pas de lien trompeur */ }
    }
    if (address) {
      // Le chemin /queue correspond a l'interface Bambuddy.
      link.href = new URL('/queue', address).href;
      link.removeAttribute('aria-disabled');
      link.textContent = 'Bambuddy avancé';
    } else {
      link.removeAttribute('href');
      link.setAttribute('aria-disabled', 'true');
      link.textContent = 'Bambuddy avancé : renseigner l’adresse dans Réglages';
    }
  }
  window.addEventListener('wylyn3d:bambuddy-url-changed', loadAdvancedLink);

  async function refreshQueue({announce = true} = {}) {
    const manager = ensureManager();
    if (!manager) return;

    try {
      const printerId = Number(window.w3SelectedPrinterId?.() || 0);
      const [queueResult, activeResult] = await Promise.allSettled([
        api("/api/bambuddy/queue"),
        printerId > 0
          ? api(`/api/mobile/queue/active?printer_id=${printerId}`)
          : Promise.resolve(null),
      ]);

      if (queueResult.status !== "fulfilled") {
        throw queueResult.reason;
      }

      pendingItems = sortQueue(
        normalizeItems(queueResult.value).filter(isPending)
      );
      printerSnapshot = activeResult.status === "fulfilled"
        ? activeResult.value
        : null;

      const currentIds = new Set(
        pendingItems.map((item) => Number(item?.id || 0))
      );

      if (announce && previousPendingIds) {
        const added = pendingItems.find(
          (item) => !previousPendingIds.has(Number(item?.id || 0))
        );
        if (added) {
          showStartProgress({
            state: "transmitted",
            message: `${itemName(added)} ajouté à la file Bambuddy — position ${added?.position ?? "?"}.`,
          });
        }
      }

      previousPendingIds = currentIds;
      renderQueue();
    }
    catch (error) {
      showManagerError(error?.message || "File Bambuddy indisponible.");
    }
  }

  function itemById(id) {
    return pendingItems.find((item) => Number(item?.id) === Number(id));
  }

  async function moveItem(id, direction, button) {
    const index = pendingItems.findIndex(
      (item) => Number(item?.id) === Number(id)
    );
    const targetIndex = index + direction;
    if (index < 0 || targetIndex < 0 || targetIndex >= pendingItems.length) return;

    const targetPosition = Number(
      pendingItems[targetIndex]?.position || targetIndex + 1
    );
    button.disabled = true;

    try {
      await api(`/api/mobile/queue-manager/${id}/position`, {
        method: "PATCH",
        body: JSON.stringify({position: targetPosition}),
      });
      await refreshQueue({announce: false});
    }
    catch (error) {
      window.alert(error?.message || "Déplacement refusé.");
      button.disabled = false;
    }
  }

  async function deleteItem(id, button) {
    const item = itemById(id);
    if (!item) return;

    const confirmed = window.confirm(
      `Retirer « ${itemName(item)} » de la file Bambuddy ?\n\nCette action ne stoppe aucune impression en cours.`
    );
    if (!confirmed) return;

    button.disabled = true;
    try {
      await api(`/api/mobile/queue-manager/${id}`, {method: "DELETE"});
      await refreshQueue({announce: false});
    }
    catch (error) {
      window.alert(error?.message || "Suppression refusée.");
      button.disabled = false;
    }
  }

  function startPreflight(id) {
    const item = itemById(id);
    if (!item) return;
    if (!window.w3RequireBridgePrinter?.('prévol d’impression')) return;
    if (!window.w3RequireMatchingPrinter?.(item.printer_id, 'prévol d’impression')) return;

    if (typeof window.__wylyn3dResumeQueueV6 !== "function") {
      window.alert("La vérification avant impression n’est pas encore disponible. Recharge la page.");
      return;
    }

    window.__wylyn3dResumeQueueV6({
      state: "queued",
      queue_item_id: Number(item.id),
      printer_id: Number(item.printer_id || 0),
      plate_id: item.plate_id,
      bed_type: item.bed_type,
      ams_mapping: item.ams_mapping,
      filename: itemName(item),
      source: "bambuddy_queue_manager_v1",
    });
  }

  function handleClick(event) {
    const button = event.target.closest("[data-action]");
    if (!button) return;
    const action = button.dataset.action;
    const id = Number(button.dataset.id || 0);

    if (action === "refresh") {
      refreshQueue({announce: false});
    }
    else if (action === "up") {
      moveItem(id, -1, button);
    }
    else if (action === "down") {
      moveItem(id, 1, button);
    }
    else if (action === "delete") {
      deleteItem(id, button);
    }
    else if (action === "start") {
      startPreflight(id);
    }
  }

  window.addEventListener('wylyn3d:printerchange', () => {
    printerSnapshot = null;
    refreshQueue({announce: false});
  });

  function boot() {
    if (!ensureManager()) {
      setTimeout(boot, 500);
      return;
    }

    ensureStartBanner();
    loadAdvancedLink();
    refreshQueue({announce: false});
    clearInterval(refreshTimer);
    refreshTimer = setInterval(() => refreshQueue(), QUEUE_POLL_MS);
  }

  window.addEventListener("wylyn3d:start-progress-v1", (event) => {
    showStartProgress(event?.detail || {});
    refreshQueue({announce: false});
  });

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", boot, {once: true});
  }
  else {
    boot();
  }
})();
