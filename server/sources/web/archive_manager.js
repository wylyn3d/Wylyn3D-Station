// WYLYN3D_ARCHIVE_CLEANUP_UI_V1
// WYLYN3D_ARCHIVE_MULTISELECT_UI_V1
(function () {
  "use strict";

  const BUTTON_ID = "wylynArchiveManagerButtonV1";
  const MODAL_ID = "wylynArchiveManagerModalV1";
  const STYLE_ID = "wylynArchiveManagerStyleV1";
  let snapshot = null;
  const keepers = new Map();
  const selectedIds = new Set();
  let batchBusy = false;
  let batchProgress = "";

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
        body?.detail || body?.message || `Erreur HTTP ${response.status}`
      );
    }
    return body;
  }

  function formatDate(value) {
    if (!value) return "date inconnue";
    const date = new Date(value);
    if (Number.isNaN(date.getTime())) return String(value);
    return new Intl.DateTimeFormat("fr-FR", {
      dateStyle: "short",
      timeStyle: "short",
    }).format(date);
  }

  function formatDuration(seconds) {
    const value = Number(seconds);
    if (!Number.isFinite(value) || value <= 0) return "durée inconnue";
    const minutes = Math.max(1, Math.round(value / 60));
    const hours = Math.floor(minutes / 60);
    const rest = minutes % 60;
    return hours ? `${hours} h ${String(rest).padStart(2, "0")}` : `${rest} min`;
  }

  function ensureStyle() {
    if (document.getElementById(STYLE_ID)) return;
    const style = document.createElement("style");
    style.id = STYLE_ID;
    style.textContent = `
      #${BUTTON_ID} {
        min-height: 42px;
        padding: 9px 14px;
        border: 1px solid #4b657c;
        border-radius: 12px;
        background: #17232e;
        color: #f4f7fb;
        font: inherit;
        font-weight: 850;
        cursor: pointer;
      }
      #${BUTTON_ID}:hover { border-color: #4db5f5; }
      #${MODAL_ID}[hidden] { display: none !important; }
      #${MODAL_ID} {
        position: fixed;
        z-index: 2300;
        inset: 0;
        display: grid;
        place-items: center;
        padding: 20px;
        background: rgba(0, 0, 0, .78);
      }
      #${MODAL_ID} .wylyn-am-dialog {
        display: grid;
        grid-template-rows: auto minmax(0, 1fr);
        width: min(1040px, calc(100vw - 28px));
        max-height: min(880px, calc(100vh - 28px));
        overflow: hidden;
        border: 1px solid #3b5266;
        border-radius: 22px;
        background: #10171e;
        color: #f3f6fa;
        box-shadow: 0 24px 80px rgba(0, 0, 0, .7);
      }
      #${MODAL_ID} .wylyn-am-head {
        display: grid;
        grid-template-columns: minmax(0, 1fr) auto;
        gap: 16px;
        align-items: start;
        padding: 20px;
        border-bottom: 1px solid #334250;
      }
      #${MODAL_ID} h2,
      #${MODAL_ID} h3,
      #${MODAL_ID} p { margin-top: 0; }
      #${MODAL_ID} .wylyn-am-subtitle {
        margin-bottom: 0;
        color: #aebac7;
        line-height: 1.45;
      }
      #${MODAL_ID} .wylyn-am-close {
        width: 48px;
        height: 48px;
        border: 0;
        border-radius: 999px;
        background: #ef3838;
        color: white;
        font-size: 1.5rem;
        font-weight: 950;
        cursor: pointer;
      }
      #${MODAL_ID} .wylyn-am-body {
        overflow: auto;
        padding: 20px;
      }
      #${MODAL_ID} .wylyn-am-status,
      #${MODAL_ID} .wylyn-am-empty,
      #${MODAL_ID} .wylyn-am-error {
        padding: 16px;
        border: 1px solid #385066;
        border-radius: 16px;
        background: #14202a;
        color: #c8d4df;
      }
      #${MODAL_ID} .wylyn-am-error {
        border-color: #9c4040;
        color: #ffb8b8;
      }
      #${MODAL_ID} .wylyn-am-summary {
        display: grid;
        grid-template-columns: repeat(3, minmax(0, 1fr));
        gap: 10px;
        margin-bottom: 18px;
      }
      #${MODAL_ID} .wylyn-am-summary > div {
        padding: 14px;
        border: 1px solid #35485a;
        border-radius: 14px;
        background: #111c25;
      }
      #${MODAL_ID} .wylyn-am-summary strong {
        display: block;
        font-size: 1.35rem;
        color: #55e493;
      }
      #${MODAL_ID} .wylyn-am-groups { display: grid; gap: 16px; }
      #${MODAL_ID} .wylyn-am-group {
        padding: 17px;
        border: 1px solid #3b4d5d;
        border-radius: 18px;
        background: #0d141a;
      }
      #${MODAL_ID} .wylyn-am-group-head {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        justify-content: space-between;
        gap: 12px;
        margin-bottom: 13px;
      }
      #${MODAL_ID} .wylyn-am-selectbar {
        position: sticky;
        z-index: 5;
        top: -1px;
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        gap: 9px;
        margin: 0 0 16px;
        padding: 12px;
        border: 1px solid #3c5367;
        border-radius: 15px;
        background: rgba(17, 28, 37, .97);
        box-shadow: 0 8px 24px rgba(0, 0, 0, .28);
      }
      #${MODAL_ID} .wylyn-am-selectbar strong {
        flex: 1 1 220px;
        color: #79d9ff;
      }
      #${MODAL_ID} .wylyn-am-selectbar button {
        min-height: 40px;
        padding: 8px 12px;
        border: 1px solid #486074;
        border-radius: 11px;
        background: #182530;
        color: #f2f6fa;
        font: inherit;
        font-weight: 850;
        cursor: pointer;
      }
      #${MODAL_ID} .wylyn-am-selectbar button.is-danger {
        border-color: #b95050;
        background: #652828;
      }
      #${MODAL_ID} .wylyn-am-selectbar button:disabled {
        opacity: .45;
        cursor: default;
      }
      #${MODAL_ID} .wylyn-am-batch-progress {
        flex-basis: 100%;
        margin: 0;
        color: #ffd071;
        font-weight: 800;
      }
      #${MODAL_ID} .wylyn-am-check {
        display: inline-flex;
        align-items: center;
        gap: 7px;
        min-height: 40px;
        padding: 7px 10px;
        border: 1px solid #47708d;
        border-radius: 11px;
        background: #122838;
        color: #e8f7ff;
        font-weight: 850;
        cursor: pointer;
      }
      #${MODAL_ID} .wylyn-am-check input {
        width: 20px;
        height: 20px;
        margin: 0;
        accent-color: #21c96b;
      }
      #${MODAL_ID} .wylyn-am-item.is-selected {
        border-color: #4db5f5;
        box-shadow: inset 4px 0 0 #4db5f5;
      }
      #${MODAL_ID} .wylyn-am-kind {
        display: inline-flex;
        margin-bottom: 7px;
        padding: 4px 9px;
        border-radius: 999px;
        background: #123d2a;
        color: #74efa8;
        font-size: .82rem;
        font-weight: 900;
      }
      #${MODAL_ID} .wylyn-am-kind.is-probable {
        background: #4a3614;
        color: #ffd26b;
      }
      #${MODAL_ID} .wylyn-am-items { display: grid; gap: 9px; }
      #${MODAL_ID} .wylyn-am-item {
        display: grid;
        grid-template-columns: minmax(0, 1fr) auto;
        gap: 14px;
        align-items: center;
        padding: 13px 14px;
        border: 1px solid #303f4d;
        border-radius: 14px;
        background: #141c23;
      }
      #${MODAL_ID} .wylyn-am-item.is-keeper {
        border-color: #16804b;
        box-shadow: inset 4px 0 0 #1bc56a;
      }
      #${MODAL_ID} .wylyn-am-item-name {
        margin: 0 0 5px;
        font-weight: 900;
        overflow-wrap: anywhere;
      }
      #${MODAL_ID} .wylyn-am-meta,
      #${MODAL_ID} .wylyn-am-protected {
        color: #a9b7c5;
        line-height: 1.4;
      }
      #${MODAL_ID} .wylyn-am-protected { color: #ffcf75; }
      #${MODAL_ID} .wylyn-am-actions {
        display: flex;
        flex-wrap: wrap;
        justify-content: flex-end;
        gap: 8px;
      }
      #${MODAL_ID} button[data-action] {
        min-height: 40px;
        padding: 8px 12px;
        border: 1px solid #486074;
        border-radius: 11px;
        background: #182530;
        color: #f2f6fa;
        font: inherit;
        font-weight: 850;
        cursor: pointer;
      }
      #${MODAL_ID} button[data-action="delete"] {
        border-color: #9a4848;
        background: #502323;
      }
      #${MODAL_ID} button[data-action="clean-group"] {
        border-color: #a6602b;
        background: #5a3419;
      }
      #${MODAL_ID} button:disabled { opacity: .45; cursor: default; }
      @media (max-width: 720px) {
        #${MODAL_ID} { padding: 8px; }
        #${MODAL_ID} .wylyn-am-dialog {
          width: calc(100vw - 16px);
          max-height: calc(100vh - 16px);
        }
        #${MODAL_ID} .wylyn-am-summary { grid-template-columns: 1fr; }
        #${MODAL_ID} .wylyn-am-item { grid-template-columns: 1fr; }
        #${MODAL_ID} .wylyn-am-actions { justify-content: stretch; }
        #${MODAL_ID} .wylyn-am-actions button { flex: 1 1 auto; }
      }
    `;
    document.head.appendChild(style);
  }

  function ensureModal() {
    let modal = document.getElementById(MODAL_ID);
    if (modal) return modal;
    ensureStyle();
    modal = document.createElement("div");
    modal.id = MODAL_ID;
    modal.hidden = true;
    modal.innerHTML = `
      <section class="wylyn-am-dialog" role="dialog" aria-modal="true" aria-labelledby="wylynAmTitleV1">
        <header class="wylyn-am-head">
          <div>
            <h2 id="wylynAmTitleV1">Nettoyage des archives</h2>
            <p class="wylyn-am-subtitle">
              Wylyn3D regroupe les copies identiques et protège tout fichier utilisé par la file ou par une impression. Les suppressions conservent les statistiques Bambuddy.
            </p>
          </div>
          <button type="button" class="wylyn-am-close" data-action="close" aria-label="Fermer">×</button>
        </header>
        <div class="wylyn-am-body">
          <div class="wylyn-am-status">Analyse des archives…</div>
        </div>
      </section>
    `;
    modal.addEventListener("click", handleClick);
    document.body.appendChild(modal);
    return modal;
  }

  function ensureButton() {
    if (document.getElementById(BUTTON_ID)) return true;
    const refresh = document.getElementById("historyRefresh");
    const panel = document.getElementById("printHistoryPanel");
    if (!refresh && !panel) return false;
    ensureStyle();
    const button = document.createElement("button");
    button.id = BUTTON_ID;
    button.type = "button";
    button.textContent = "🧹 Gérer les doublons";
    button.addEventListener("click", openModal);
    if (refresh?.parentElement) {
      refresh.parentElement.appendChild(button);
    }
    else {
      panel.prepend(button);
    }
    return true;
  }

  function keeperFor(group) {
    const configured = Number(keepers.get(group.id));
    if (group.items.some((item) => Number(item.id) === configured)) {
      return configured;
    }
    const recommended = Number(group.recommended_keeper_id);
    keepers.set(group.id, recommended);
    return recommended;
  }

  function groupById(groupId) {
    return snapshot?.groups?.find((group) => group.id === groupId) || null;
  }

  function itemById(itemId) {
    for (const group of snapshot?.groups || []) {
      const item = group.items.find((candidate) => Number(candidate.id) === Number(itemId));
      if (item) return {group, item};
    }
    return null;
  }

  function selectableItems() {
    const items = [];
    for (const group of snapshot?.groups || []) {
      const keeperId = keeperFor(group);
      for (const item of group.items || []) {
        if (item.can_delete && Number(item.id) !== keeperId) {
          items.push({group, item});
        }
      }
    }
    return items;
  }

  function pruneSelection() {
    const valid = new Set(
      selectableItems().map(({item}) => Number(item.id))
    );
    for (const itemId of Array.from(selectedIds)) {
      if (!valid.has(Number(itemId))) selectedIds.delete(Number(itemId));
    }
  }

  function selectedItems() {
    pruneSelection();
    return selectableItems().filter(
      ({item}) => selectedIds.has(Number(item.id))
    );
  }

  function setSelected(items, value) {
    for (const {item} of items) {
      const itemId = Number(item.id);
      if (value) selectedIds.add(itemId);
      else selectedIds.delete(itemId);
    }
  }

  function render() {
    const modal = ensureModal();
    const body = modal.querySelector(".wylyn-am-body");
    const summary = snapshot?.summary || {};
    const groups = Array.isArray(snapshot?.groups) ? snapshot.groups : [];
    pruneSelection();
    const selectable = selectableItems();
    const chosen = selectedItems();
    const allSelected = selectable.length > 0 && chosen.length === selectable.length;

    const summaryHtml = `
      <div class="wylyn-am-summary">
        <div><strong>${Number(summary.groups || 0)}</strong> groupe(s) détecté(s)</div>
        <div><strong>${Number(summary.duplicate_items || 0)}</strong> copie(s) supplémentaire(s)</div>
        <div><strong>${Number(summary.deletable_items || 0)}</strong> suppression(s) sûre(s)</div>
      </div>
    `;

    if (!groups.length) {
      body.innerHTML = summaryHtml + `
        <div class="wylyn-am-empty">
          Aucun groupe de doublons détecté. Les archives uniques et les historiques d’impression restent inchangés.
        </div>
      `;
      return;
    }

    const selectbarHtml = `
      <div class="wylyn-am-selectbar">
        <strong>${chosen.length} archive(s) sélectionnée(s) sur ${selectable.length} supprimable(s)</strong>
        <button type="button" data-action="select-all" ${batchBusy || !selectable.length ? "disabled" : ""}>
          ${allSelected ? "Tout est sélectionné" : "Tout sélectionner"}
        </button>
        <button type="button" data-action="clear-selection" ${batchBusy || !chosen.length ? "disabled" : ""}>
          Tout désélectionner
        </button>
        <button type="button" class="is-danger" data-action="delete-selection" ${batchBusy || !chosen.length ? "disabled" : ""}>
          ${batchBusy ? "Suppression en cours…" : `Supprimer la sélection (${chosen.length})`}
        </button>
        ${batchProgress ? `<p class="wylyn-am-batch-progress">${escapeHtml(batchProgress)}</p>` : ""}
      </div>
    `;

    const groupHtml = groups.map((group) => {
      const keeperId = keeperFor(group);
      const deletable = group.items.filter(
        (item) => item.can_delete && Number(item.id) !== keeperId
      );
      const allGroupSelected = deletable.length > 0 && deletable.every(
        (item) => selectedIds.has(Number(item.id))
      );
      const groupActions = [];
      if (deletable.length) {
        groupActions.push(
          `<button type="button" data-action="toggle-group" data-group-id="${escapeHtml(group.id)}" ${batchBusy ? "disabled" : ""}>` +
          `${allGroupSelected ? "Désélectionner le groupe" : `Sélectionner les ${deletable.length} supprimable(s)`}` +
          `</button>`
        );
      }
      if (group.kind === "exact" && deletable.length) {
        groupActions.push(
          `<button type="button" data-action="clean-group" data-group-id="${escapeHtml(group.id)}" ${batchBusy ? "disabled" : ""}>` +
          `Supprimer ${deletable.length} copie(s) inutilisée(s)</button>`
        );
      }
      const groupAction = groupActions.join("");

      const items = group.items.map((item) => {
        const itemId = Number(item.id);
        const isKeeper = itemId === keeperId;
        const canSelect = item.can_delete && !isKeeper;
        const isSelected = canSelect && selectedIds.has(itemId);
        const reasons = Array.isArray(item.protection_reasons)
          ? item.protection_reasons.join(" · ")
          : "";
        const grams = Number(item.filament_used_grams);
        const meta = [
          `archive #${item.id}`,
          formatDate(item.created_at),
          formatDuration(item.print_time_seconds),
          Number.isFinite(grams) && grams > 0 ? `${grams.toFixed(1)} g` : "poids inconnu",
          item.filament_type || "matière inconnue",
        ].join(" · ");

        let actions = "";
        if (isKeeper) {
          actions = `<button type="button" disabled>Copie conservée</button>`;
        }
        else if (!item.can_delete) {
          actions = `<button type="button" data-action="keep" data-group-id="${escapeHtml(group.id)}" data-id="${item.id}">Conserver celle-ci</button><button type="button" disabled>Protégée</button>`;
        }
        else {
          actions = `
            <label class="wylyn-am-check">
              <input type="checkbox" data-action="toggle-select" data-id="${item.id}" ${isSelected ? "checked" : ""} ${batchBusy ? "disabled" : ""}>
              Sélectionner
            </label>
            <button type="button" data-action="keep" data-group-id="${escapeHtml(group.id)}" data-id="${item.id}" ${batchBusy ? "disabled" : ""}>Conserver celle-ci</button>
            <button type="button" data-action="delete" data-id="${item.id}" ${batchBusy ? "disabled" : ""}>Supprimer</button>
          `;
        }

        return `
          <article class="wylyn-am-item${isKeeper ? " is-keeper" : ""}${isSelected ? " is-selected" : ""}">
            <div>
              <p class="wylyn-am-item-name">${escapeHtml(item.name)}</p>
              <div class="wylyn-am-meta">${escapeHtml(meta)}</div>
              ${reasons ? `<div class="wylyn-am-protected">🔒 ${escapeHtml(reasons)}</div>` : ""}
            </div>
            <div class="wylyn-am-actions">${actions}</div>
          </article>
        `;
      }).join("");

      return `
        <section class="wylyn-am-group">
          <div class="wylyn-am-group-head">
            <div>
              <span class="wylyn-am-kind${group.kind === "probable" ? " is-probable" : ""}">${escapeHtml(group.label)}</span>
              <h3>${escapeHtml(group.name)} — ${group.items.length} archives</h3>
              ${group.kind === "probable" ? `<p class="wylyn-am-subtitle">Même nom et mêmes caractéristiques techniques : vérifie les lignes avant toute suppression.</p>` : ""}
            </div>
            <div class="wylyn-am-actions">${groupAction}</div>
          </div>
          <div class="wylyn-am-items">${items}</div>
        </section>
      `;
    }).join("");

    body.innerHTML = summaryHtml + selectbarHtml + `<div class="wylyn-am-groups">${groupHtml}</div>`;
  }

  async function load() {
    const modal = ensureModal();
    const body = modal.querySelector(".wylyn-am-body");
    body.innerHTML = `<div class="wylyn-am-status">Analyse des archives et de la file Bambuddy…</div>`;
    try {
      snapshot = await api("/api/mobile/archive-manager");
      render();
    }
    catch (error) {
      body.innerHTML = `<div class="wylyn-am-error">${escapeHtml(error?.message || "Archives indisponibles.")}</div>`;
    }
  }

  function openModal() {
    const modal = ensureModal();
    modal.hidden = false;
    document.body.classList.add("wylyn-archive-modal-open");
    load();
  }

  function closeModal() {
    const modal = ensureModal();
    modal.hidden = true;
    document.body.classList.remove("wylyn-archive-modal-open");
  }

  async function deleteArchive(item, button) {
    button.disabled = true;
    try {
      const impact = await api(`/api/mobile/archive-manager/${item.id}/impact`);
      if (impact?.can_delete !== true) {
        throw new Error(
          `Suppression protégée : ${(impact?.protection_reasons || []).join(", ")}`
        );
      }
      const confirmed = window.confirm(
        `Supprimer l’archive « ${item.name} » (#${item.id}) ?\n\n` +
        "Ses fichiers seront retirés de Bambuddy, mais ses statistiques resteront conservées. " +
        "Cette action ne touche ni la file active ni une impression en cours."
      );
      if (!confirmed) {
        button.disabled = false;
        return;
      }
      await api(`/api/mobile/archive-manager/${item.id}`, {method: "DELETE"});
      selectedIds.delete(Number(item.id));
      document.getElementById("historyRefresh")?.click();
      await load();
    }
    catch (error) {
      window.alert(error?.message || "Suppression refusée.");
      button.disabled = false;
    }
  }

  async function cleanExactGroup(group, button) {
    const keeperId = keeperFor(group);
    const candidates = group.items.filter(
      (item) => item.can_delete && Number(item.id) !== keeperId
    );
    if (!candidates.length) return;
    const confirmed = window.confirm(
      `Supprimer ${candidates.length} copie(s) strictement identique(s) de « ${group.name} » ?\n\n` +
      `L’archive #${keeperId} sera conservée. Les statistiques Bambuddy resteront conservées.`
    );
    if (!confirmed) return;

    button.disabled = true;
    const errors = [];
    for (const item of candidates) {
      try {
        const impact = await api(`/api/mobile/archive-manager/${item.id}/impact`);
        if (impact?.can_delete !== true) {
          throw new Error("archive désormais protégée");
        }
        await api(`/api/mobile/archive-manager/${item.id}`, {method: "DELETE"});
      }
      catch (error) {
        errors.push(`#${item.id} : ${error?.message || "refusée"}`);
      }
    }
    document.getElementById("historyRefresh")?.click();
    await load();
    if (errors.length) {
      window.alert("Certaines suppressions ont été refusées :\n" + errors.join("\n"));
    }
  }

  async function deleteSelection() {
    const candidates = selectedItems();
    if (!candidates.length || batchBusy) return;

    const groupCount = new Set(candidates.map(({group}) => group.id)).size;
    const confirmed = window.confirm(
      `Supprimer ${candidates.length} archive(s) sélectionnée(s), répartie(s) dans ${groupCount} groupe(s) ?\n\n` +
      "Chaque archive sera contrôlée une nouvelle fois avant sa suppression. " +
      "Les fichiers seront retirés de Bambuddy, mais les statistiques resteront conservées. " +
      "Les archives protégées ne seront jamais supprimées."
    );
    if (!confirmed) return;

    batchBusy = true;
    batchProgress = `Préparation de ${candidates.length} suppression(s)…`;
    render();

    const errors = [];
    let deleted = 0;
    for (let index = 0; index < candidates.length; index += 1) {
      const {item} = candidates[index];
      batchProgress = `Contrôle et suppression ${index + 1}/${candidates.length} — archive #${item.id}`;
      const progress = ensureModal().querySelector(".wylyn-am-batch-progress");
      if (progress) progress.textContent = batchProgress;

      try {
        const impact = await api(`/api/mobile/archive-manager/${item.id}/impact`);
        if (impact?.can_delete !== true) {
          const reasons = (impact?.protection_reasons || []).join(", ");
          throw new Error(reasons || "archive désormais protégée");
        }
        await api(`/api/mobile/archive-manager/${item.id}`, {method: "DELETE"});
        selectedIds.delete(Number(item.id));
        deleted += 1;
      }
      catch (error) {
        errors.push(`#${item.id} : ${error?.message || "suppression refusée"}`);
      }
    }

    batchBusy = false;
    batchProgress = "";
    document.getElementById("historyRefresh")?.click();
    await load();

    if (errors.length) {
      window.alert(
        `${deleted} archive(s) supprimée(s).\n` +
        `${errors.length} archive(s) conservée(s) :\n\n` +
        errors.join("\n")
      );
    }
  }

  function handleClick(event) {
    if (event.target.id === MODAL_ID) {
      closeModal();
      return;
    }
    const button = event.target.closest("[data-action]");
    if (!button) return;
    const action = button.dataset.action;
    if (action === "close") {
      closeModal();
      return;
    }
    if (batchBusy) return;

    if (action === "toggle-select") {
      const itemId = Number(button.dataset.id);
      if (button.checked) selectedIds.add(itemId);
      else selectedIds.delete(itemId);
      render();
    }
    else if (action === "select-all") {
      setSelected(selectableItems(), true);
      render();
    }
    else if (action === "clear-selection") {
      selectedIds.clear();
      render();
    }
    else if (action === "toggle-group") {
      const group = groupById(button.dataset.groupId);
      if (!group) return;
      const keeperId = keeperFor(group);
      const items = (group.items || [])
        .filter((item) => item.can_delete && Number(item.id) !== keeperId)
        .map((item) => ({group, item}));
      const allSelected = items.length > 0 && items.every(
        ({item}) => selectedIds.has(Number(item.id))
      );
      setSelected(items, !allSelected);
      render();
    }
    else if (action === "delete-selection") {
      deleteSelection();
    }
    else if (action === "keep") {
      const itemId = Number(button.dataset.id);
      selectedIds.delete(itemId);
      keepers.set(button.dataset.groupId, itemId);
      pruneSelection();
      render();
    }
    else if (action === "delete") {
      const found = itemById(Number(button.dataset.id));
      if (found) deleteArchive(found.item, button);
    }
    else if (action === "clean-group") {
      const group = groupById(button.dataset.groupId);
      if (group?.kind === "exact") cleanExactGroup(group, button);
    }
  }

  function boot() {
    if (!ensureButton()) {
      setTimeout(boot, 500);
      return;
    }
    ensureModal();
  }

  window.addEventListener("keydown", (event) => {
    if (event.key === "Escape" && !ensureModal().hidden) closeModal();
  });

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", boot, {once: true});
  }
  else {
    boot();
  }
})();

/* WYLYN3D_ARCHIVE_UI_COMPACT_V1 */
(function () {
  var SID = "wylyn3dAmCompactStyleV1";

  function css() {
    if (document.getElementById(SID)) return;
    var s = document.createElement("style");
    s.id = SID;
    s.textContent =
      ".wylyn-am-selectbar{" +
      "z-index:50!important;" +
      "top:0!important;" +
      "background:#111c25!important;" +
      "box-shadow:0 10px 22px rgba(0,0,0,.55)!important}" +
      ".wylyn-am-subtitle{" +
      "margin-top:.4rem;font-size:.85rem;line-height:1.4}" +
      ".wylyn-am-dialog.wylyn-am-help-off " +
      ".wylyn-am-subtitle{display:none}" +
      ".wylyn-am-helpbtn{" +
      "min-height:34px;min-width:34px;padding:0 10px;" +
      "margin-right:6px;border:1px solid #4b657c;" +
      "border-radius:999px;background:#17232e;color:#cfe6f7;" +
      "font:inherit;font-weight:850;cursor:pointer}" +
      ".wylyn-am-headtools{" +
      "display:flex;align-items:center;gap:6px;flex:0 0 auto}" +
      "@media(max-width:760px){" +
      ".wylyn-am-dialog h2{font-size:1.15rem}" +
      ".wylyn-am-head{margin-bottom:8px!important}}";
    document.head.appendChild(s);
  }

  function enhance() {
    var head = document.querySelector(".wylyn-am-head");
    if (!head || head.dataset.w3Compact) return;

    var close = head.querySelector(".wylyn-am-close");
    var dialog = head.closest(".wylyn-am-dialog");
    if (!close || !dialog) return;

    head.dataset.w3Compact = "1";
    dialog.classList.add("wylyn-am-help-off");

    var tools = document.createElement("div");
    tools.className = "wylyn-am-headtools";

    var help = document.createElement("button");
    help.type = "button";
    help.className = "wylyn-am-helpbtn";
    help.textContent = "?";
    help.title = "Afficher ou masquer l'explication";
    help.setAttribute("aria-label", "Aide");

    help.addEventListener("click", function (e) {
      e.preventDefault();
      e.stopPropagation();
      dialog.classList.toggle("wylyn-am-help-off");
    });

    close.parentNode.insertBefore(tools, close);
    tools.appendChild(help);
    tools.appendChild(close);
  }

  css();
  enhance();

  new MutationObserver(function () {
    css();
    enhance();
  }).observe(document.body, {
    childList: true,
    subtree: true
  });
})();

/* WYLYN3D_ARCHIVE_UI_COMPACT_V2 */
(function () {
  var SID = "wylyn3dAmCompactStyleV2";
  if (document.getElementById(SID)) return;

  var s = document.createElement("style");
  s.id = SID;
  s.textContent =
    "@media(max-width:760px){" +

    "#wylyn3dArchiveManagerModalV1," +
    "[id*='ArchiveManagerModal']{" +
    "place-items:start center!important;" +
    "padding:8px!important}" +

    ".wylyn-am-dialog{" +
    "width:100%!important;" +
    "max-height:calc(100vh - 16px)!important;" +
    "padding:12px!important}" +

    ".wylyn-am-dialog h2{" +
    "font-size:1.05rem!important;" +
    "line-height:1.2!important;" +
    "white-space:nowrap!important}" +

    ".wylyn-am-head{margin-bottom:6px!important}" +

    ".wylyn-am-selectbar{" +
    "gap:6px!important;" +
    "padding:8px!important;" +
    "margin-bottom:8px!important;" +
    "border-radius:12px!important}" +

    ".wylyn-am-selectbar strong{" +
    "flex:1 1 100%!important;" +
    "font-size:.8rem!important;" +
    "line-height:1.25!important}" +

    ".wylyn-am-selectbar button{" +
    "flex:1 1 auto!important;" +
    "min-height:34px!important;" +
    "padding:5px 9px!important;" +
    "font-size:.78rem!important;" +
    "border-radius:9px!important}" +

    ".wylyn-am-helpbtn{" +
    "min-height:30px!important;" +
    "min-width:30px!important;" +
    "padding:0 8px!important}" +

    ".wylyn-am-close{" +
    "width:34px!important;" +
    "height:34px!important;" +
    "line-height:1!important}" +

    "}";

  document.head.appendChild(s);
})();

/* WYLYN3D_ARCHIVE_HIDE_FLOATERS_V1 */
(function () {
  var SID = "wylyn3dAmHideFloatStyleV1";
  var CLS = "w3-am-open";

  if (!document.getElementById(SID)) {
    var s = document.createElement("style");
    s.id = SID;
    s.textContent =
      "body." + CLS + " #wylyn3dP1sLightQuickButtonV1," +
      "body." + CLS + " #wylyn3dCameraQuickButtonV2," +
      "body." + CLS + " #wylyn3dMobileNextActionDockV1," +
      "body." + CLS + " [id*='QuickButton']," +
      "body." + CLS + " [id*='NextActionDock']," +
      "body." + CLS + " [id*='QuickSettings']{" +
      "display:none!important;" +
      "visibility:hidden!important;" +
      "pointer-events:none!important}";
    document.head.appendChild(s);
  }

  function modalOpen() {
    var list = document.querySelectorAll(
      "[id*='ArchiveManagerModal'],[id*='ArchiveManager']"
    );

    for (var i = 0; i < list.length; i++) {
      var m = list[i];
      if (m.tagName === "BUTTON") continue;
      if (m.hidden) continue;
      var st = window.getComputedStyle(m);
      if (st.display !== "none" && st.position === "fixed") {
        return true;
      }
    }
    return false;
  }

  function sync() {
    document.body.classList.toggle(CLS, modalOpen());
  }

  sync();

  new MutationObserver(sync).observe(document.documentElement, {
    childList: true,
    subtree: true,
    attributes: true,
    attributeFilter: ["hidden", "style", "class"]
  });
})();
