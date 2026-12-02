(() => {
  "use strict";

  const TABS = [
    { id: "spools", label: "Bobines", icon: "⚖" },
    { id: "bambuddy", label: "Bambuddy", icon: "▤" },
    { id: "models", label: "Modèles", icon: "⌕" },
    { id: "prints", label: "Impression", icon: "▣" },
    { id: "settings", label: "Réglages", icon: "⚙" },
  ];

  const ACTIVE_CLASS = "wylyn-tab-active";
  const ITEM_ATTR = "data-wylyn-tab";
  const NAV_ID = "wylynAppNav";
  const SETTINGS_ID = "wylynSettingsPanel";

  function $(id) {
    return document.getElementById(id);
  }

  function mark(element, tab) {
    if (!element) return;
    element.setAttribute(ITEM_ATTR, tab);
  }

  function makeSettingsPanel() {
    if ($(SETTINGS_ID)) return $(SETTINGS_ID);

    const section = document.createElement("section");
    section.id = SETTINGS_ID;
    section.className = "card wylyn-settings-panel";
    section.setAttribute(ITEM_ATTR, "settings");
    section.innerHTML = `
      <div class="wylyn-settings-head">
        <div>
          <div class="wylyn-settings-kicker">Wylyn3D Station</div>
          <h2>Réglages et état</h2>
          <p>
            Cette première version centralise l'état de l'application.
            Les réglages matériels seront ajoutés ici progressivement.
          </p>
        </div>
        <span class="badge neutral">UI V1</span>
      </div>

      <div class="wylyn-settings-grid">
        <article class="wylyn-settings-item">
          <span>Bridge</span>
          <strong id="wylynSettingsBridge">—</strong>
        </article>

        <article class="wylyn-settings-item">
          <span>Bambuddy</span>
          <strong id="wylynSettingsBambuddy">—</strong>
        </article>

        <article class="wylyn-settings-item">
          <span>Mode application</span>
          <strong id="wylynSettingsPwa">—</strong>
        </article>

        <article class="wylyn-settings-item">
          <span>Navigation</span>
          <strong>Bobines · Modèles · Impression · Réglages</strong>
        </article>
      </div>

      <p class="wylyn-settings-note">
        Aucun contrôle imprimante n'est déplacé ou modifié par cette navigation.
      </p>
    `;

    const main = document.querySelector("main.layout");
    if (main) {
      main.appendChild(section);
    }

    return section;
  }

  function mirrorStatus(sourceId, targetId) {
    const source = $(sourceId);
    const target = $(targetId);

    if (!source || !target) return;

    const update = () => {
      target.textContent = String(source.textContent || "").trim() || "—";
    };

    update();

    new MutationObserver(update).observe(source, {
      subtree: true,
      childList: true,
      characterData: true,
      attributes: true,
    });
  }

  function updatePwaStatus() {
    const target = $("wylynSettingsPwa");
    if (!target) return;

    const standalone =
      window.matchMedia?.("(display-mode: standalone)")?.matches ||
      window.navigator.standalone === true;

    target.textContent = standalone
      ? "Application installée"
      : "Navigateur";
  }

  function buildNav() {
    if ($(NAV_ID)) return;

    const nav = document.createElement("nav");
    nav.id = NAV_ID;
    nav.className = "wylyn-app-nav";
    nav.setAttribute("aria-label", "Navigation Wylyn3D");

    for (const tab of TABS) {
      const button = document.createElement("button");
      button.type = "button";
      button.className = "wylyn-app-nav-button";
      button.dataset.wylynOpenTab = tab.id;
      button.setAttribute("aria-selected", "false");
      button.innerHTML = `
        <span class="wylyn-app-nav-icon" aria-hidden="true">${tab.icon}</span>
        <span class="wylyn-app-nav-label">${tab.label}</span>
      `;
      nav.appendChild(button);
    }

    const main = document.querySelector("main.layout");
    if (main) {
      main.insertAdjacentElement("beforebegin", nav);
    }
    else {
      document.body.prepend(nav);
    }

    nav.addEventListener("click", (event) => {
      const button = event.target.closest("[data-wylyn-open-tab]");
      if (!button) return;

      openTab(button.dataset.wylynOpenTab, {
        scrollTop: true,
        remember: true,
      });
    });
  }

  function organiseExistingPanels() {
    const main = document.querySelector("main.layout");
    if (!main) return;

    main.querySelectorAll(
      ":scope > .balance-card, " +
      ":scope > .nfc-card, " +
      ":scope > .workflow-card, " +
      ":scope > .creation-card, " +
      ":scope > .association-card"
    ).forEach((element) => mark(element, "spools"));

    main.querySelectorAll(
      ":scope > .queue-card, " +
      ":scope > #printHistoryPanel"
    ).forEach((element) => mark(element, "prints"));

    const makerworld = $("makerworldMobilePanel");
    if (makerworld) {
      mark(makerworld, "models");

      if (makerworld.parentElement !== main) {
        main.appendChild(makerworld);
      }
    }

    makeSettingsPanel();
  }

  function validTab(tab) {
    return TABS.some((item) => item.id === tab);
  }

  function openTab(tab, options = {}) {
    const selected = validTab(tab) ? tab : "spools";
    const scrollTop = options.scrollTop === true;
    const remember = options.remember !== false;

    document.querySelectorAll(`[${ITEM_ATTR}]`).forEach((element) => {
      const active = element.getAttribute(ITEM_ATTR) === selected;
      element.classList.toggle(ACTIVE_CLASS, active);
      element.hidden = !active;
    });

    document.querySelectorAll("[data-wylyn-open-tab]").forEach((button) => {
      const active = button.dataset.wylynOpenTab === selected;
      button.classList.toggle("active", active);
      button.setAttribute("aria-selected", active ? "true" : "false");
    });

    document.body.dataset.wylynCurrentTab = selected;

    if (remember) {
      try {
        sessionStorage.setItem("wylyn3d.currentTab", selected);
      }
      catch (_) {}
    }

    if (scrollTop) {
      window.scrollTo({ top: 0, behavior: "instant" });
    }

    window.dispatchEvent(
      new CustomEvent("wylyn3d:tabchange", {
        detail: { tab: selected },
      })
    );
  }

  window.wylynOpenTab = openTab;

  function initialTab() {
    const params = new URLSearchParams(location.search);

    if (params.get("makerworld_share") || params.get("makerworld_url")) {
      return "models";
    }

    try {
      const remembered = sessionStorage.getItem("wylyn3d.currentTab");
      if (validTab(remembered)) return remembered;
    }
    catch (_) {}

    return "spools";
  }

  function init() {
    organiseExistingPanels();
    buildNav();

    mirrorStatus("bridgeStatus", "wylynSettingsBridge");
    mirrorStatus("bambuddyStatus", "wylynSettingsBambuddy");
    updatePwaStatus();

    openTab(initialTab(), {
      scrollTop: false,
      remember: false,
    });
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", init, { once: true });
  }
  else {
    init();
  }
})();

/* WYLYN3D_MODELS_PRINT_SEPARATION_V1
 *
 * UI ONLY.
 *
 * Objectif :
 * - Modèles = réception + analyse du lien MakerWorld ;
 * - Impression = profil, pipeline, plateau, préparation,
 *   imports récents, file et historique.
 *
 * Aucun endpoint n'est appelé ici.
 * Les nœuds DOM existants sont DÉPLACÉS, pas clonés :
 * leurs IDs, états et event listeners restent donc intacts.
 */
(() => {
  "use strict";

  const PANEL_ID = "wylynPrintWorkflowPanel";
  const MOUNT_ID = "wylynPrintWorkflowMount";
  const CONTINUE_ID = "wylynContinueToPrintTab";
  const BACK_ID = "wylynBackToModelsTab";

  let observer = null;
  let syncing = false;

  function $(id) {
    return document.getElementById(id);
  }

  function currentTab() {
    return document.body.dataset.wylynCurrentTab || "spools";
  }

  function reapplyCurrentTab() {
    if (typeof window.wylynOpenTab !== "function") {
      return;
    }

    window.wylynOpenTab(currentTab(), {
      scrollTop: false,
      remember: false,
    });
  }

  function openTab(tab) {
    if (typeof window.wylynOpenTab !== "function") {
      return;
    }

    window.wylynOpenTab(tab, {
      scrollTop: true,
      remember: true,
    });
  }

  function ensurePrintPanel() {
    let panel = $(PANEL_ID);
    if (panel) {
      return panel;
    }

    const main = document.querySelector("main.layout");
    if (!main) {
      return null;
    }

    panel = document.createElement("section");
    panel.id = PANEL_ID;
    panel.className = "card wylyn-print-workflow-panel";
    panel.setAttribute("data-wylyn-tab", "prints");

    panel.innerHTML = `
      <div class="wylyn-print-workflow-head">
        <div>
          <div class="wylyn-print-workflow-kicker">
            Préparation
          </div>
          <h2>Préparer une impression</h2>
          <p>
            Le modèle est choisi dans l’onglet Modèles.
            Profil, plateau, contrôles et préparation se font ici.
          </p>
        </div>

        <button
          type="button"
          id="${BACK_ID}"
          class="secondary wylyn-print-back-button"
        >
          ← Modèles
        </button>
      </div>

      <div
        id="${MOUNT_ID}"
        class="wylyn-print-workflow-mount"
      >
        <div
          class="wylyn-print-workflow-empty"
          data-wylyn-print-empty
        >
          Analyse d’abord un modèle MakerWorld, ou choisis
          un fichier parmi les imports récents ci-dessous.
        </div>
      </div>
    `;

    const queueCard = main.querySelector(":scope > .queue-card");

    if (queueCard) {
      queueCard.insertAdjacentElement("beforebegin", panel);
    }
    else {
      main.appendChild(panel);
    }

    $(BACK_ID)?.addEventListener("click", () => {
      openTab("models");
    });

    reapplyCurrentTab();

    return panel;
  }

  function mount() {
    ensurePrintPanel();
    return $(MOUNT_ID);
  }

  function ensureContinueButton() {
    const result = $("makerworldResult");
    const importBox = $("makerworldImportBox");

    if (!result || !importBox) {
      $(CONTINUE_ID)?.remove();
      return;
    }

    let button = $(CONTINUE_ID);

    if (!button) {
      button = document.createElement("button");
      button.id = CONTINUE_ID;
      button.type = "button";
      button.className =
        "mw-primary-button wylyn-continue-print-button";
      button.textContent = "Continuer vers Impression →";

      button.addEventListener("click", () => {
        openTab("prints");
      });

      result.appendChild(button);
    }
  }

  function moveImportBox() {
    const target = mount();
    const box = $("makerworldImportBox");

    if (!target || !box || box.parentElement === target) {
      return false;
    }

    const empty = target.querySelector("[data-wylyn-print-empty]");

    if (empty) {
      empty.insertAdjacentElement("afterend", box);
    }
    else {
      target.prepend(box);
    }

    return true;
  }

  function moveDashboardInfo() {
    const target = mount();
    const makerworld = $("makerworldMobilePanel");

    if (!target || !makerworld) {
      return false;
    }

    const infoGrid = makerworld.querySelector(":scope > .mw-info-grid");

    if (!infoGrid || infoGrid.parentElement === target) {
      return false;
    }

    infoGrid.classList.add("wylyn-print-mw-info-grid");
    target.appendChild(infoGrid);

    return true;
  }

  function updateEmptyState() {
    const target = mount();
    if (!target) {
      return;
    }

    const empty = target.querySelector("[data-wylyn-print-empty]");
    if (!empty) {
      return;
    }

    const hasCurrentModel = Boolean($("makerworldImportBox"));
    const recent = $("makerworldRecentImports");

    const recentText = String(
      recent?.textContent || ""
    ).trim();

    const hasUsefulRecent =
      Boolean(recent) &&
      recentText !== "" &&
      !/^chargement/i.test(recentText);

    empty.hidden = hasCurrentModel || hasUsefulRecent;
  }

  function sync() {
    if (syncing) {
      return;
    }

    syncing = true;

    try {
      ensurePrintPanel();

      /*
       * makerworldImportBox est recréé à chaque nouvelle analyse.
       * On déplace LE MÊME nœud après sa création :
       * ses selects et listeners restent intacts.
       */
      const importMoved = moveImportBox();

      /*
       * Réappliquer l'onglet UNIQUEMENT lorsqu'un noeud vient de
       * changer de parent. Auparavant on le faisait à chaque frame,
       * y compris après l'événement tabchange que cela générait.
       */
      const dashboardMoved = moveDashboardInfo();

      ensureContinueButton();
      updateEmptyState();
      if (importMoved || dashboardMoved) reapplyCurrentTab();
    }
    finally {
      syncing = false;
    }
  }

  let syncScheduled = false;
  function scheduleSync() {
    if (syncScheduled) return;
    syncScheduled = true;
    window.requestAnimationFrame(() => {
      syncScheduled = false;
      sync();
    });
  }

  function init() {
    sync();

    observer = new MutationObserver(scheduleSync);

    observer.observe(document.body, {
      childList: true,
      subtree: true,
    });

    window.addEventListener(
      "wylyn3d:tabchange",
      scheduleSync
    );
  }

  if (document.readyState === "loading") {
    document.addEventListener(
      "DOMContentLoaded",
      init,
      { once: true }
    );
  }
  else {
    init();
  }
})();

/* WYLYN3D_COMPACT_PRINT_UI_V1
 *
 * UI ONLY — aucun appel réseau.
 * Les contenus existants sont masqués/affichés, jamais recréés.
 */
(() => {
  "use strict";

  const STORAGE_PREFIX = "wylyn3d.compact.";

  function storageGet(key, fallback) {
    try {
      const value = localStorage.getItem(STORAGE_PREFIX + key);
      return value === null ? fallback : value === "1";
    }
    catch (_) {
      return fallback;
    }
  }

  function storageSet(key, value) {
    try {
      localStorage.setItem(
        STORAGE_PREFIX + key,
        value ? "1" : "0"
      );
    }
    catch (_) {}
  }

  function makeToggle({
    key,
    heading,
    content,
    defaultCollapsed = true,
  }) {
    if (!heading || !content) {
      return;
    }

    const owner =
      heading.closest(".mw-info-card, .queue-card");

    if (!owner || owner.dataset.wylynCollapsible === "1") {
      return;
    }

    owner.dataset.wylynCollapsible = "1";
    owner.classList.add("wylyn-collapsible-card");

    const button = document.createElement("button");
    button.type = "button";
    button.className = "wylyn-collapse-toggle";
    button.setAttribute("aria-expanded", "false");

    const title = document.createElement("span");
    title.className = "wylyn-collapse-title";
    title.textContent =
      String(heading.textContent || "").trim();

    const chevron = document.createElement("span");
    chevron.className = "wylyn-collapse-chevron";
    chevron.setAttribute("aria-hidden", "true");
    chevron.textContent = "⌄";

    button.append(title, chevron);

    /*
     * Pour Imports récents, on remplace seulement le h3.
     * Pour la file, on garde la barre de titre existante
     * et on insère le bouton juste après.
     */
    if (heading.tagName === "H3") {
      heading.replaceWith(button);
    }
    else {
      const cardTitle = heading.closest(".card-title");
      if (cardTitle) {
        cardTitle.insertAdjacentElement("afterend", button);
      }
      else {
        heading.insertAdjacentElement("afterend", button);
      }
    }

    let collapsed =
      storageGet(key, defaultCollapsed);

    function render() {
      content.hidden = collapsed;
      button.classList.toggle("is-collapsed", collapsed);
      button.setAttribute(
        "aria-expanded",
        collapsed ? "false" : "true"
      );
      chevron.textContent = collapsed ? "⌄" : "⌃";
    }

    button.addEventListener("click", () => {
      collapsed = !collapsed;
      storageSet(key, collapsed);
      render();
    });

    render();
  }

  function installRecentImports() {
    const container =
      document.getElementById("makerworldRecentImports");

    if (!container) {
      return;
    }

    const card = container.closest(".mw-info-card");
    const heading = card?.querySelector("h3");

    if (
      !heading ||
      !/imports récents/i.test(
        String(heading.textContent || "")
      )
    ) {
      return;
    }

    makeToggle({
      key: "recent-imports-collapsed",
      heading,
      content: container,
      defaultCollapsed: true,
    });
  }

  function installQueue() {
    const content =
      document.getElementById("queueList");

    const card = content?.closest(".queue-card");
    const heading = card?.querySelector(".card-title h2");

    if (!content || !heading) {
      return;
    }

    makeToggle({
      key: "print-queue-collapsed",
      heading,
      content,
      defaultCollapsed: true,
    });
  }

  function renameHistory() {
    const title =
      document.querySelector(
        "#printHistoryPanel .history-heading h2"
      );

    if (
      title &&
      /historique des prints/i.test(
        String(title.textContent || "")
      )
    ) {
      title.textContent = "Historique des impressions";
    }
  }

  function sync() {
    installRecentImports();
    installQueue();
    renameHistory();
  }

  function init() {
    sync();

    new MutationObserver(() => {
      window.requestAnimationFrame(sync);
    }).observe(document.body, {
      childList: true,
      subtree: true,
    });
  }

  if (document.readyState === "loading") {
    document.addEventListener(
      "DOMContentLoaded",
      init,
      { once: true }
    );
  }
  else {
    init();
  }
})();

// W3_P22A_MOBILE_PRINT_TOOLS_TOGGLE_20261025
// Pure UI visibility only; no printer or network commands are issued.
(() => {
  'use strict';
  const BUTTON_ID = 'w3MobilePrinterToolsToggle';
  const STORAGE_KEY = 'wylyn3d.mobilePrinterToolsHidden.v1';
  const HIDDEN_CLASS = 'w3-p22a-tools-hidden';

  function storedHidden() {
    try { return localStorage.getItem(STORAGE_KEY) === '1'; }
    catch (_) { return false; }
  }
  function remember(hidden) {
    try { localStorage.setItem(STORAGE_KEY, hidden ? '1' : '0'); }
    catch (_) { /* blocked storage: toggle still works for this page */ }
  }
  function render(button, hidden) {
    document.body.classList.toggle(HIDDEN_CLASS, hidden);
    button.textContent = hidden ? '🖨️' : '−';
    const accessible = hidden
      ? 'Afficher les contrôles imprimante'
      : 'Masquer les contrôles imprimante';
    button.setAttribute('aria-label', accessible);
    button.setAttribute('title', accessible);
    button.setAttribute('aria-pressed', hidden ? 'false' : 'true');
    button.dataset.toolsHidden = hidden ? 'true' : 'false';
  }
  function init() {
    if (!document.body || document.getElementById(BUTTON_ID)) return;
    const button = document.createElement('button');
    button.type = 'button';
    button.id = BUTTON_ID;
    button.className = 'w3-p22a-tools-toggle';
    button.setAttribute('aria-controls',
      'wylyn3dCameraQuickButtonV2 wylyn3dPrintSettingsButtonV1 wylyn3dP1sLightQuickButtonV1');
    document.body.appendChild(button);
    render(button, storedHidden());
    button.addEventListener('click', (event) => {
      event.preventDefault();
      event.stopPropagation();
      const nextHidden = !document.body.classList.contains(HIDDEN_CLASS);
      render(button, nextHidden);
      remember(nextHidden);
    });
  }
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', init, { once: true });
  } else {
    init();
  }
})();
